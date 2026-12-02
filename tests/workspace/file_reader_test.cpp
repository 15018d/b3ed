// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/file_reader.hpp"

#include <doctest/doctest.h>

#include <condition_variable>
#include <mutex>

#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace std::chrono_literals;

namespace {
struct Completion {
    std::mutex mutex;
    std::condition_variable condition;
    void wake() {
        const std::scoped_lock lock(mutex);
        condition.notify_all();
    }
    bool wait(const std::shared_ptr<FileReader::Ticket>& ticket) {
        std::unique_lock lock(mutex);
        return condition.wait_for(lock, 3s, [&] { return ticket->ready(); });
    }
};
struct Gate {
    std::mutex mutex;
    std::condition_variable condition;
    bool entered = false;
    void block(const std::function<bool()>& cancelled) {
        std::unique_lock lock(mutex);
        entered = true;
        condition.notify_all();
        while (!cancelled()) condition.wait_for(lock, 10ms);
    }
    bool wait() {
        std::unique_lock lock(mutex);
        return condition.wait_for(lock, 3s, [&] { return entered; });
    }
};
}  // namespace

TEST_CASE("file reader: existing and new files transfer ownership once") {
    const test::TempDir dir;
    const auto path = dir.path() / "source.txt";
    REQUIRE(fs::write_file_atomic(path, "text\r\n"));
    Completion completion;
    FileReader reader([&] { completion.wake(); });
    const auto first = reader.submit(path);
    const auto second = reader.submit(dir.path() / "new.txt");
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(completion.wait(first));
    REQUIRE(completion.wait(second));
    auto result = first->take();
    REQUIRE(result);
    REQUIRE(*result);
    CHECK((**result).buffer->document().text().text() == "text\n");
    CHECK((**result).buffer->document().line_ending() == LineEnding::CRLF);
    CHECK((**result).buffer->disk_digest().has_value());
    CHECK_FALSE(first->take());
    auto created = second->take();
    REQUIRE(created);
    REQUIRE(*created);
    CHECK_FALSE((**created).buffer->disk_revision());
    CHECK_FALSE(std::filesystem::exists(dir.path() / "new.txt"));
}

TEST_CASE("file reader: disk comparison uses an immutable editor snapshot") {
    const test::TempDir dir;
    const auto path = dir.path() / "diff.txt";
    REQUIRE(fs::write_file_atomic(path, "common\r\ndisk\r\n"));
    Document editor("common\nlocal\n", LineEnding::LF);
    Completion completion;
    FileReader reader([&] { completion.wake(); });
    const auto ticket = reader.submit(path, std::nullopt, editor.save_snapshot());
    REQUIRE(ticket);
    REQUIRE(editor.insert(0, "later"));
    REQUIRE(completion.wait(ticket));
    const auto result = ticket->take();
    REQUIRE(result);
    REQUIRE(*result);
    const auto& diff = (**result).comparison;
    CHECK(diff.find("Format on disk: UTF-8 CRLF") != std::string::npos);
    CHECK(diff.find("Format in editor: UTF-8 LF") != std::string::npos);
    CHECK(diff.find("@@ -2,1 +2,1 @@\n-disk\n+local\n") != std::string::npos);
    CHECK(diff.find("later") == std::string::npos);
    CHECK((**result).buffer->document().text().text() == "common\ndisk\n");
}

TEST_CASE("file reader: reload compares UTF-8 boundaries, preserves document identity and undo") {
    const test::TempDir dir;
    const auto path = dir.path() / "source.txt";
    REQUIRE(fs::write_file_atomic(path, "same:é:end"));
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    auto& buffer = **opened;
    auto* identity = &buffer.document();
    REQUIRE(buffer.document().insert(0, "local:"));
    const auto source = buffer.reload_source();
    REQUIRE(fs::write_file_atomic(path, "same:ê:end\r\n"));
    Completion completion;
    FileReader reader([&] { completion.wake(); });
    const auto ticket = reader.submit(path, source);
    REQUIRE(ticket);
    REQUIRE(completion.wait(ticket));
    auto result = ticket->take();
    REQUIRE(result);
    REQUIRE(*result);
    auto& reply = **result;
    REQUIRE(reply.reload);
    CHECK(buffer.document().text().text() == "local:same:é:end");
    REQUIRE(buffer.finish_reload(*reply.reload, *reply.buffer));
    CHECK(&buffer.document() == identity);
    CHECK(buffer.document().text().text() == "same:ê:end\n");
    CHECK(buffer.document().line_ending() == LineEnding::CRLF);
    CHECK_FALSE(buffer.is_modified());
    REQUIRE(buffer.document().undo());
    CHECK(buffer.document().text().text() == "local:same:é:end");
    CHECK(buffer.is_modified());
    REQUIRE(buffer.document().redo());
    CHECK_FALSE(buffer.is_modified());
}

TEST_CASE("file reader: reload rejects newer edits, undo round trips, format changes and renames") {
    const test::TempDir dir;
    const auto path = dir.path() / "source.txt";
    REQUIRE(fs::write_file_atomic(path, "base"));
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    auto& buffer = **opened;
    auto reply = FileReader::read(path, buffer.reload_source(), {});
    REQUIRE(reply);
    REQUIRE(reply->reload);
    SUBCASE("edit") {
        REQUIRE(buffer.document().insert(0, "new"));
    }
    SUBCASE("undo to original") {
        REQUIRE(buffer.document().insert(0, "new"));
        REQUIRE(buffer.document().undo());
    }
    SUBCASE("format") {
        buffer.document().set_encoding(Encoding::Utf16LE, true);
    }
    SUBCASE("rename") {
        buffer.set_path(dir.path() / "renamed.txt");
    }
    const auto snapshot = buffer.document().save_snapshot();
    CHECK_FALSE(buffer.finish_reload(*reply->reload, *reply->buffer));
    CHECK(buffer.document().text().text() == snapshot.text.text());
    CHECK(buffer.document().encoding() == snapshot.encoding);
}

TEST_CASE("file reader: removal and replacement after reading cannot become the disk baseline") {
    const test::TempDir dir;
    const auto path = dir.path() / "source.txt";
    REQUIRE(fs::write_file_atomic(path, "base"));
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    auto& buffer = **opened;
    auto reply = FileReader::read(path, buffer.reload_source(), {});
    REQUIRE(reply);
    REQUIRE(reply->reload);
    SUBCASE("replacement") {
        REQUIRE(fs::write_file_atomic(path, "foreign"));
    }
    SUBCASE("removal") {
        REQUIRE(std::filesystem::remove(path));
    }
    CHECK_FALSE(buffer.finish_reload(*reply->reload, *reply->buffer));
    CHECK(buffer.document().text().text() == "base");
    CHECK(buffer.changed_on_disk());
}

TEST_CASE("file reader: missing reload does not create or erase a document") {
    const test::TempDir dir;
    const auto path = dir.path() / "missing.txt";
    Buffer buffer(std::make_shared<Document>("keep"), path);
    const auto result = FileReader::read(path, buffer.reload_source(), {});
    CHECK_FALSE(result);
    CHECK(buffer.document().text().text() == "keep");
    CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("file reader: cancellation is bounded and pending tickets are acknowledged on shutdown") {
    const test::TempDir dir;
    Gate gate;
    Completion completion;
    std::shared_ptr<FileReader::Ticket> first, queued;
    {
        FileReader reader([&] { completion.wake(); },
                          [&](const auto& path, auto source, const auto& cancelled) {
                              gate.block(cancelled);
                              return FileReader::read(path, std::move(source), cancelled);
                          });
        first = reader.submit(dir.path() / "first.txt");
        REQUIRE(first);
        REQUIRE(gate.wait());
        queued = reader.submit(dir.path() / "second.txt");
        REQUIRE(queued);
        for (int i = 0; i < 63; ++i) REQUIRE(reader.submit(dir.path() / "queued.txt"));
        CHECK_FALSE(reader.submit(dir.path() / "overflow.txt"));
        CHECK_FALSE(first->take());
    }
    REQUIRE(first->ready());
    REQUIRE(queued->ready());
    auto a = first->take();
    auto b = queued->take();
    REQUIRE(a);
    REQUIRE(b);
    CHECK_FALSE(*a);
    CHECK_FALSE(*b);
}

TEST_CASE("file reader: cancellation discards a completed read before publication to UI") {
    const test::TempDir dir;
    Completion completion;
    Gate gate;
    FileReader reader([&] { completion.wake(); },
                      [&](const auto& path, auto source, const auto& cancelled) {
                          auto result = FileReader::read(path, std::move(source), cancelled);
                          gate.block(cancelled);
                          return result;
                      });
    const auto ticket = reader.submit(dir.path() / "new.txt");
    REQUIRE(ticket);
    REQUIRE(gate.wait());
    ticket->cancel();
    REQUIRE(completion.wait(ticket));
    auto result = ticket->take();
    REQUIRE(result);
    CHECK_FALSE(*result);
}
