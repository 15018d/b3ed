// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/file_saver.hpp"

#include <doctest/doctest.h>

#include <condition_variable>
#include <mutex>
#include <thread>

#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "workspace/buffer.hpp"

using namespace b3ed;
using namespace std::chrono_literals;

namespace {
struct Gate {
    std::mutex mutex;
    std::condition_variable condition;
    bool entered = false;
    bool released = false;
    void block(const std::function<bool()>& cancelled) {
        std::unique_lock lock(mutex);
        entered = true;
        condition.notify_all();
        while (!released && !cancelled()) condition.wait_for(lock, 10ms);
    }
    bool wait() {
        std::unique_lock lock(mutex);
        return condition.wait_for(lock, 3s, [this] { return entered; });
    }
    void release() {
        const std::scoped_lock lock(mutex);
        released = true;
        condition.notify_all();
    }
};
struct Completion {
    std::mutex mutex;
    std::condition_variable condition;
    void wake() {
        const std::scoped_lock lock(mutex);
        condition.notify_all();
    }
    bool wait(const std::shared_ptr<FileSaver::Ticket>& ticket) {
        std::unique_lock lock(mutex);
        return condition.wait_for(lock, 3s, [&] { return ticket->ready(); });
    }
};
std::string read(const std::filesystem::path& path) {
    const auto value = fs::read_file(path);
    REQUIRE(value);
    return *value;
}
}  // namespace

TEST_CASE(
    "file saver: worker saves the captured state and UI completion preserves new edits and undo") {
    const test::TempDir dir;
    const auto path = dir.path() / "source.txt";
    REQUIRE(fs::write_file_atomic(path, "base"));
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    auto& buffer = **opened;
    auto& document = buffer.document();
    REQUIRE(document.insert(4, "A", {.group = 7}));
    document.seal_undo_group();
    const auto snapshot = document.save_snapshot();
    Gate gate;
    Completion completion;
    FileSaver saver([&] { completion.wake(); },
                    [&](const auto& state, const auto& target, const auto& options,
                        const auto& policy, const auto& cancelled) {
                        gate.block(cancelled);
                        return save_document_snapshot(state, target, options, policy, cancelled);
                    });
    const auto ticket = saver.submit(snapshot, path);
    REQUIRE(ticket);
    REQUIRE(gate.wait());
    REQUIRE(document.insert(5, "B", {.group = 7}));
    document.set_encoding(Encoding::Utf16LE, true);
    document.set_line_ending(LineEnding::CRLF);
    int saved = 0;
    const auto main_thread = std::this_thread::get_id();
    auto connection = buffer.on_saved().connect([&](const auto&) {
        CHECK(std::this_thread::get_id() == main_thread);
        ++saved;
    });
    gate.release();
    REQUIRE(completion.wait(ticket));
    CHECK(read(path) == "baseA");
    CHECK(saved == 0);
    CHECK(document.is_modified());
    const auto result = ticket->result();
    REQUIRE_FALSE(result.error);
    buffer.finish_save(snapshot, path, result, false);
    CHECK(saved == 1);
    CHECK(document.text().text() == "baseAB");
    CHECK(document.is_modified());
    REQUIRE(document.undo());
    CHECK(document.text().text() == "baseA");
    CHECK(document.is_modified());
    document.set_encoding(snapshot.encoding, snapshot.bom);
    document.set_line_ending(snapshot.line_ending);
    CHECK_FALSE(document.is_modified());
    REQUIRE(document.redo());
    CHECK(document.is_modified());
}

TEST_CASE("file saver: completion does not adopt an external revision written after publication") {
    const test::TempDir dir;
    const auto path = dir.path() / "source.txt";
    REQUIRE(fs::write_file_atomic(path, "base"));
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    auto& buffer = **opened;
    REQUIRE(buffer.document().insert(4, "saved"));
    const auto snapshot = buffer.document().save_snapshot();
    const auto result = save_document_snapshot(snapshot, path);
    REQUIRE_FALSE(result.error);
    REQUIRE(fs::write_file_atomic(path, "external"));
    buffer.finish_save(snapshot, path, result, false);
    CHECK(buffer.changed_on_disk());
    CHECK(buffer.disk_revision() == result.revision);
    CHECK(read(path) == "external");
}

TEST_CASE(
    "file saver: automatic saves protect foreign contents but tolerate metadata-only changes") {
    const test::TempDir dir;
    const auto path = dir.path() / "source.txt";
    REQUIRE(fs::write_file_atomic(path, "base"));
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    auto& buffer = **opened;
    REQUIRE(buffer.document().insert(4, "saved"));
    const SavePolicy policy{true, buffer.disk_revision(), buffer.disk_digest()};
    std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() + 5s);
    auto result = save_document_snapshot(buffer.document().save_snapshot(), path, {}, policy);
    REQUIRE_FALSE(result.error);
    CHECK(read(path) == "basesaved");
    REQUIRE(fs::write_file_atomic(path, "foreign"));
    result = save_document_snapshot(buffer.document().save_snapshot(), path, {}, policy);
    REQUIRE(result.error);
    CHECK(result.error->code == fs::kErrorConflict);
    CHECK_FALSE(result.published);
    CHECK(read(path) == "foreign");
}

TEST_CASE("file saver: replacement between serialization and publication is a conflict") {
    const test::TempDir dir;
    const auto path = dir.path() / "source.txt";
    REQUIRE(fs::write_file_atomic(path, "base"));
    const Document document("snapshot");
    int checks = 0;
    const auto result = save_document_snapshot(document.save_snapshot(), path, {}, {}, [&] {
        if (++checks == 3) REQUIRE(fs::write_file_atomic(path, "foreign"));
        return false;
    });
    REQUIRE(result.error);
    CHECK(result.error->code == fs::kErrorConflict);
    CHECK_FALSE(result.published);
    CHECK(read(path) == "foreign");
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path()),
                        std::filesystem::directory_iterator{}) == 1);
}

TEST_CASE(
    "file saver: cancellation before publication keeps the destination and cleans temporary "
    "files") {
    const test::TempDir dir;
    const auto path = dir.path() / "source.txt";
    REQUIRE(fs::write_file_atomic(path, "base"));
    const Document document(std::string(1024 * 1024, 'x'));
    int checks = 0;
    const auto result = save_document_snapshot(document.save_snapshot(), path, {}, {},
                                               [&] { return ++checks >= 3; });
    REQUIRE(result.error);
    CHECK(result.error->code == fs::kErrorWriteCancelled);
    CHECK_FALSE(result.published);
    CHECK(read(path) == "base");
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path()),
                        std::filesystem::directory_iterator{}) == 1);
}

TEST_CASE(
    "file saver: late cancellation preserves the published result and queued writes stay ordered") {
    const test::TempDir dir;
    const auto path = dir.path() / "source.txt";
    Gate gate;
    Completion completion;
    FileSaver saver([&] { completion.wake(); },
                    [&](const auto& state, const auto& target, const auto& options,
                        const auto& policy, const auto& cancelled) {
                        auto result =
                            save_document_snapshot(state, target, options, policy, cancelled);
                        gate.block(cancelled);
                        return result;
                    });
    const Document first("first");
    const Document second("second");
    const auto a = saver.submit(first.save_snapshot(), path);
    REQUIRE(a);
    REQUIRE(gate.wait());
    const auto b = saver.submit(second.save_snapshot(), path);
    REQUIRE(b);
    a->cancel();
    gate.release();
    REQUIRE(completion.wait(a));
    REQUIRE(completion.wait(b));
    CHECK(a->result().published);
    CHECK_FALSE(a->result().error);
    CHECK(b->result().published);
    CHECK_FALSE(b->result().error);
    CHECK(read(path) == "second");
}

TEST_CASE("file saver: worker shutdown acknowledges cancellation of active and queued snapshots") {
    const test::TempDir dir;
    Gate gate;
    std::shared_ptr<FileSaver::Ticket> a, b;
    {
        FileSaver saver({}, [&](const auto& state, const auto& target, const auto& options,
                                const auto& policy, const auto& cancelled) {
            gate.block(cancelled);
            return save_document_snapshot(state, target, options, policy, cancelled);
        });
        const Document document("snapshot");
        a = saver.submit(document.save_snapshot(), dir.path() / "one.txt");
        REQUIRE(a);
        REQUIRE(gate.wait());
        b = saver.submit(document.save_snapshot(), dir.path() / "two.txt");
        REQUIRE(b);
    }
    CHECK(a->ready());
    CHECK(b->ready());
    CHECK(a->result().error.has_value());
    CHECK(b->result().error.has_value());
    CHECK(std::filesystem::is_empty(dir.path()));
}

TEST_CASE(
    "file saver: published durability errors preserve dirty state and the Save As destination") {
    const test::TempDir dir;
    Buffer buffer(std::make_shared<Document>(), 1);
    REQUIRE(buffer.document().insert(0, "snapshot"));
    const auto snapshot = buffer.document().save_snapshot();
    const auto path = dir.path() / "new.txt";
    auto result = save_document_snapshot(snapshot, path);
    REQUIRE_FALSE(result.error);
    result.error = Error{1, "directory flush failed"};
    buffer.finish_save(snapshot, path, result, true);
    CHECK(buffer.path() == path);
    CHECK(buffer.is_modified());
    CHECK(buffer.auto_save().paused());
    CHECK_FALSE(buffer.changed_on_disk());
    CHECK(read(path) == "snapshot");
}

TEST_CASE("file saver: completing an old snapshot retains the deadline for newer edits") {
    AutoSave automatic;
    automatic.configure(AutoSave::Mode::kAfterDelay, 100ms);
    const auto now = AutoSave::Clock::now();
    automatic.on_edit(now);
    automatic.wait_for_io();
    automatic.on_edit(now + 10ms);
    automatic.on_saved(true, now + 20ms);
    CHECK(automatic.deadline() == now + 110ms);
    automatic.on_saved(false, now + 30ms);
    CHECK_FALSE(automatic.deadline());
}

TEST_CASE(
    "file saver: queue is bounded and a cancelled queued job is acknowledged without writing") {
    const test::TempDir dir;
    Gate gate;
    Completion completion;
    FileSaver saver([&] { completion.wake(); },
                    [&](const auto& state, const auto& target, const auto& options,
                        const auto& policy, const auto& cancelled) {
                        gate.block(cancelled);
                        return save_document_snapshot(state, target, options, policy, cancelled);
                    });
    const Document document("snapshot");
    const auto active = saver.submit(document.save_snapshot(), dir.path() / "active.txt");
    REQUIRE(active);
    REQUIRE(gate.wait());
    std::vector<std::shared_ptr<FileSaver::Ticket>> queued;
    for (int i = 0; i < 64; ++i) {
        auto ticket = saver.submit(document.save_snapshot(), dir.path() / std::to_string(i));
        REQUIRE(ticket);
        ticket->cancel();
        CHECK_FALSE(ticket->ready());
        queued.push_back(std::move(ticket));
    }
    CHECK_FALSE(saver.submit(document.save_snapshot(), dir.path() / "overflow.txt"));
    gate.release();
    for (const auto& ticket : queued) {
        REQUIRE(completion.wait(ticket));
        CHECK_FALSE(ticket->result().published);
        REQUIRE(ticket->result().error);
        CHECK(ticket->result().error->code == fs::kErrorWriteCancelled);
    }
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path()),
                        std::filesystem::directory_iterator{}) == 1);
}

TEST_CASE("file saver: failure of an old snapshot does not consume edits made while writing") {
    const test::TempDir dir;
    Buffer buffer(std::make_shared<Document>(), dir.path() / "new.txt");
    buffer.auto_save().configure(AutoSave::Mode::kAfterDelay, 100ms);
    REQUIRE(buffer.document().insert(0, "first"));
    const auto snapshot = buffer.document().save_snapshot();
    buffer.auto_save().wait_for_io();
    REQUIRE(buffer.document().insert(5, "second"));
    SavedDocument failed;
    failed.error = Error{1, "disk full"};
    buffer.finish_save(snapshot, *buffer.path(), failed, false);
    CHECK_FALSE(buffer.auto_save().paused());
    CHECK(buffer.auto_save().deadline().has_value());
    buffer.finish_save(buffer.document().save_snapshot(), *buffer.path(), failed, false);
    CHECK(buffer.auto_save().paused());
    CHECK_FALSE(buffer.auto_save().deadline());
}

TEST_CASE("file saver: cancellation while Auto Save is off allows scheduling after reenabling") {
    const test::TempDir dir;
    Buffer buffer(std::make_shared<Document>(), dir.path() / "new.txt");
    buffer.auto_save().configure(AutoSave::Mode::kAfterDelay, 100ms);
    REQUIRE(buffer.document().insert(0, "first"));
    const auto snapshot = buffer.document().save_snapshot();
    buffer.auto_save().wait_for_io();
    buffer.auto_save().configure(AutoSave::Mode::kOff, 100ms);
    SavedDocument cancelled;
    cancelled.error = Error{fs::kErrorWriteCancelled, "cancelled"};
    buffer.finish_save(snapshot, *buffer.path(), cancelled, false);
    CHECK_FALSE(buffer.auto_save().deadline());
    CHECK_FALSE(buffer.auto_save().paused());
    buffer.auto_save().configure(AutoSave::Mode::kAfterDelay, 100ms);
    CHECK(buffer.auto_save().deadline().has_value());
}

TEST_CASE("file saver: new files report a revision after temporary-name cleanup") {
    const test::TempDir dir;
    const auto path = dir.path() / "new.txt";
    const Document document("snapshot");
    const auto result = save_document_snapshot(document.save_snapshot(), path);
    REQUIRE_FALSE(result.error);
    REQUIRE(result.published);
    const auto revision = fs::file_revision(path);
    REQUIRE(revision);
    CHECK(result.revision == *revision);
    CHECK(result.mtime == fs::modification_time(path));
}

TEST_CASE(
    "file saver: snapshot serialization runs concurrently with edits without changing its bytes") {
    const test::TempDir dir;
    const auto path = dir.path() / "parallel.txt";
    const std::string original(2 * 1024 * 1024, 'a');
    Buffer buffer(std::make_shared<Document>(original), path);
    const auto snapshot = buffer.document().save_snapshot();
    Gate gate;
    Completion completion;
    FileSaver saver([&] { completion.wake(); },
                    [&](const auto& state, const auto& target, const auto& options,
                        const auto& policy, const auto& cancelled) {
                        int checks = 0;
                        return save_document_snapshot(state, target, options, policy, [&] {
                            if (++checks == 2) gate.block(cancelled);
                            std::this_thread::yield();
                            return cancelled();
                        });
                    });
    const auto ticket = saver.submit(snapshot, path);
    REQUIRE(ticket);
    REQUIRE(gate.wait());
    gate.release();
    for (int i = 0; i < 500; ++i) REQUIRE(buffer.document().insert(0, "x"));
    REQUIRE(completion.wait(ticket));
    const auto result = ticket->result();
    REQUIRE_FALSE(result.error);
    buffer.finish_save(snapshot, path, result, false);
    CHECK(read(path) == original);
    CHECK(buffer.document().text().size() == original.size() + 500);
    CHECK(buffer.is_modified());
}

TEST_CASE("file saver: IME postponement restores a focus-triggered deadline suspended by writing") {
    AutoSave automatic;
    automatic.configure(AutoSave::Mode::kOnFocusChange, 100ms);
    const auto now = AutoSave::Clock::now();
    automatic.on_edit(now);
    automatic.on_editor_blur(now);
    automatic.wait_for_io();
    automatic.on_saved(true, now + 10ms);
    CHECK_FALSE(automatic.deadline());
    automatic.postpone(now + 20ms);
    CHECK(automatic.deadline() == now + 120ms);
}
