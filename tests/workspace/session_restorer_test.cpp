// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/session_restorer.hpp"

#include <doctest/doctest.h>

#include <condition_variable>

#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "workspace/workspace.hpp"

using namespace b3ed;
using namespace std::chrono_literals;

namespace {
SessionText saved_text(std::string_view content) {
    const PieceTree tree(content);
    return {.key = "backup", .text = tree.snapshot()};
}
Session session_with(const std::filesystem::path& path) {
    Session session;
    SessionBuffer buffer{.path = path, .syntax = "cpp", .unsaved = saved_text("edited")};
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    buffer.unsaved->disk_revision = (*opened)->disk_revision().value_or("");
    buffer.unsaved->disk_digest = (*opened)->disk_digest();
    buffer.unsaved->disk_mtime = mtime_ticks((*opened)->disk_mtime());
    session.buffers.push_back(std::move(buffer));
    SessionGroup group;
    group.views.push_back({.buffer = 0});
    session.groups = {group, group};
    session.layout.children.resize(2);
    session.layout.weights = {0.3, 0.7};
    session.active_group = 1;
    return session;
}
}  // namespace

TEST_CASE(
    "session restorer: background recovery owns documents, unsaved history and split metadata") {
    const test::TempDir dir;
    const auto file = dir.path() / "source.cpp";
    REQUIRE(fs::write_file_atomic(file, "base"));
    const auto session = session_with(file);
    SessionStore store(dir.path() / "session");
    REQUIRE(store.save(session));
    std::mutex mutex;
    std::condition_variable condition;
    bool notified = false;
    const auto caller = std::this_thread::get_id();
    bool worker_notified = false;
    SessionRestorer restorer(store.dir(), [&] {
        const std::scoped_lock lock(mutex);
        worker_notified = std::this_thread::get_id() != caller;
        notified = true;
        condition.notify_all();
    });
    {
        std::unique_lock lock(mutex);
        REQUIRE(condition.wait_for(lock, 3s, [&] { return notified; }));
        CHECK(worker_notified);
    }
    REQUIRE(restorer.ready());
    auto result = restorer.take();
    REQUIRE(result);
    REQUIRE(*result);
    auto& restored = **result;
    REQUIRE(restored.session);
    CHECK(restored.session->layout == session.layout);
    CHECK(restored.session->active_group == 1);
    REQUIRE(restored.buffers.size() == 1);
    auto& buffer = *restored.buffers.front();
    CHECK(buffer.document().text().text() == "edited");
    CHECK(buffer.is_modified());
    CHECK_FALSE(buffer.auto_save().conflict());
    REQUIRE(buffer.document().undo());
    CHECK(buffer.document().text().text() == "base");
    CHECK_FALSE(buffer.is_modified());
    CHECK_FALSE(restorer.take());
}

TEST_CASE(
    "session restorer: changed, deleted and metadata-only source files keep the correct baseline") {
    const test::TempDir dir;
    const auto file = dir.path() / "source.cpp";
    REQUIRE(fs::write_file_atomic(file, "base"));
    SessionStore store(dir.path() / "session");
    REQUIRE(store.save(session_with(file)));
    bool conflict = true;
    SUBCASE("changed") {
        REQUIRE(fs::write_file_atomic(file, "foreign"));
    }
    SUBCASE("deleted") {
        REQUIRE(std::filesystem::remove(file));
    }
    SUBCASE("same bytes") {
        REQUIRE(fs::write_file_atomic(file, "base"));
        conflict = false;
    }
    auto result = SessionRestorer::load(store.dir(), {});
    REQUIRE(result);
    REQUIRE(result->buffers.size() == 1);
    REQUIRE(result->buffers.front());
    CHECK(result->buffers.front()->document().text().text() == "edited");
    CHECK(result->buffers.front()->auto_save().conflict() == conflict);
    CHECK(result->changed.empty() == !conflict);
}

TEST_CASE("session restorer: an unreadable original does not discard its recovered text") {
    const test::TempDir dir;
    const auto file = dir.path() / "source.cpp";
    REQUIRE(fs::write_file_atomic(file, "base"));
    SessionStore store(dir.path() / "session");
    REQUIRE(store.save(session_with(file)));
    REQUIRE(std::filesystem::remove(file));
    REQUIRE(std::filesystem::create_directory(file));
    auto result = SessionRestorer::load(store.dir(), {});
    REQUIRE(result);
    REQUIRE(result->buffers.size() == 1);
    REQUIRE(result->buffers.front());
    CHECK_FALSE(result->buffers.front()->path());
    CHECK(result->buffers.front()->document().text().text() == "edited");
    CHECK(result->buffers.front()->is_modified());
    CHECK_FALSE(result->warnings.empty());
}

TEST_CASE("session restorer: cancellation preserves canonical metadata and backup files") {
    const test::TempDir dir;
    const auto file = dir.path() / "source.cpp";
    REQUIRE(fs::write_file_atomic(file, "base"));
    SessionStore store(dir.path() / "session");
    REQUIRE(store.save(session_with(file)));
    const auto before = fs::read_file(store.session_file());
    REQUIRE(before);
    int probes = 0;
    const auto result = SessionRestorer::load(store.dir(), [&] { return ++probes == 4; });
    CHECK_FALSE(result);
    const auto after = fs::read_file(store.session_file());
    REQUIRE(after);
    CHECK(*after == *before);
    const auto backup = fs::read_file(store.dir() / "buffers/backup.txt");
    REQUIRE(backup);
    CHECK(*backup == "edited");
}

TEST_CASE("session restorer: destruction cancels its owned worker") {
    const test::TempDir dir;
    std::atomic<bool> entered{false}, cancelled{false};
    {
        SessionRestorer restorer(dir.path(), {},
                                 [&](const auto&, const auto& stop) -> Result<RestoredSession> {
                                     entered = true;
                                     while (!stop()) std::this_thread::yield();
                                     cancelled = true;
                                     return Error{0, "cancelled"};
                                 });
        while (!entered) std::this_thread::yield();
    }
    CHECK(cancelled);
}

TEST_CASE("session restorer: a missing backup fails before deleting other recovery data") {
    const test::TempDir dir;
    const auto file = dir.path() / "source.cpp";
    REQUIRE(fs::write_file_atomic(file, "base"));
    auto session = session_with(file);
    auto other = saved_text("other draft");
    other.key = "other";
    session.buffers.push_back({.path = std::nullopt, .unsaved = std::move(other)});
    session.groups.front().views.push_back({.buffer = 1});
    SessionStore store(dir.path() / "session");
    REQUIRE(store.save(session));
    const auto before = fs::read_file(store.session_file());
    REQUIRE(before);
    REQUIRE(std::filesystem::remove(store.dir() / "buffers/backup.txt"));
    CHECK_FALSE(SessionRestorer::load(store.dir(), {}));
    const auto after = fs::read_file(store.session_file());
    REQUIRE(after);
    CHECK(*after == *before);
    const auto kept = fs::read_file(store.dir() / "buffers/other.txt");
    REQUIRE(kept);
    CHECK(*kept == "other draft");
}

TEST_CASE(
    "session restorer: recovery copies use distinct untitled names and retain their document") {
    const test::TempDir dir;
    Workspace workspace;
    auto& live = workspace.new_untitled();
    REQUIRE(live.document().insert(0, "live"));
    auto recovered = std::make_unique<Buffer>(std::make_shared<Document>("base"),
                                              std::filesystem::path("source.cpp"));
    REQUIRE(recovered->document().insert(0, "recovered"));
    const auto* document = &recovered->document();
    auto& added = workspace.add_recovered(std::move(recovered), "Recovered source.cpp");
    CHECK(&added.document() == document);
    CHECK_FALSE(added.path());
    CHECK(added.is_modified());
    CHECK(added.untitled_number() != live.untitled_number());
    CHECK(live.document().text().text() == "live");
    REQUIRE(added.document().undo());
    CHECK(added.document().text().text() == "base");
    CHECK(added.is_modified());
    REQUIRE(added.save_as(dir.path() / "copy.txt"));
    CHECK_FALSE(added.is_modified());
}
