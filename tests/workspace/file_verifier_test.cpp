// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/file_verifier.hpp"

#include <doctest/doctest.h>

#include <future>
#include <vector>

#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "workspace/buffer.hpp"

using namespace b3ed;
using namespace std::chrono_literals;

TEST_CASE("file verifier: bounds queued work and cancellation leaves room for a new request") {
    std::promise<void> entered;
    std::promise<void> release;
    auto gate = release.get_future().share();
    std::promise<void> completed;
    const auto done = completed.get_future();
    std::atomic<int> calls{0};
    std::atomic<bool> cancelled_active{false};
    FileVerifier verifier(
        [&] { completed.set_value(); },
        [&](const auto&, auto, const auto& cancelled) -> Result<std::optional<std::string>> {
            if (++calls == 1) {
                entered.set_value();
                gate.wait();
                cancelled_active = cancelled();
            }
            return std::optional<std::string>{"verified"};
        });
    // Освобождает worker и при REQUIRE, до деструктора сервиса.
    // NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): локальная защита fixture
    struct Release {
        std::promise<void>* signal = nullptr;
        bool released = false;
        void open() {
            if (!std::exchange(released, true)) signal->set_value();
        }
        ~Release() { open(); }
    } guard{&release};
    const auto started = entered.get_future();
    const auto active = verifier.submit("active", "digest");
    REQUIRE(active);
    REQUIRE(started.wait_for(3s) == std::future_status::ready);
    std::vector<std::shared_ptr<FileVerifier::Ticket>> queued;
    for (int i = 0; i < 64; ++i) {
        auto ticket = verifier.submit("queued", "digest");
        REQUIRE(ticket);
        queued.push_back(std::move(ticket));
    }
    CHECK_FALSE(verifier.submit("overflow", "digest"));
    for (const auto& ticket : queued) ticket->cancel();
    active->cancel();
    const auto next = verifier.submit("new", "digest");
    REQUIRE(next);
    // Отменённые tickets готовы для UI даже до освобождения worker.
    CHECK(active->ready());
    CHECK(queued.front()->ready());
    guard.open();
    REQUIRE(done.wait_for(3s) == std::future_status::ready);
    CHECK(calls == 2);
    CHECK(cancelled_active);
    CHECK(next->ready());
    const auto result = next->result();
    REQUIRE(result);
    CHECK(*result == std::optional<std::string>{"verified"});
}

TEST_CASE(
    "file verifier: buffer lifetime changes cancel active verification without waiting for IO") {
    const test::TempDir dir;
    const auto path = dir.path() / "a";
    REQUIRE(fs::write_file_atomic(path, "original"));
    std::promise<void> entered;
    const auto started = entered.get_future();
    std::promise<void> release;
    auto gate = release.get_future().share();
    std::atomic<bool> saw_cancel{false};
    std::promise<void> checked;
    const auto checked_result = checked.get_future();
    const auto verifier = std::make_shared<FileVerifier>(
        nullptr,
        [&](const auto&, auto, const auto& cancelled) -> Result<std::optional<std::string>> {
            entered.set_value();
            gate.wait();
            saw_cancel = cancelled();
            checked.set_value();
            return std::optional<std::string>{};
        });
    // NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): локальная защита fixture
    struct Release {
        std::promise<void>* signal = nullptr;
        bool released = false;
        void open() {
            if (!std::exchange(released, true)) signal->set_value();
        }
        ~Release() { open(); }
    } guard{&release};
    auto buffer = Buffer::open(path);
    REQUIRE(buffer);
    (*buffer)->set_file_verifier(verifier);
    std::filesystem::permissions(path, std::filesystem::perms::owner_exec,
                                 std::filesystem::perm_options::add);
    REQUIRE((*buffer)->changed_on_disk());
    const auto ticket = (*buffer)->disk_verification();
    REQUIRE(ticket);
    REQUIRE(started.wait_for(3s) == std::future_status::ready);
    SUBCASE("closing the buffer") {
        buffer->reset();
    }
    SUBCASE("deleting the file") {
        REQUIRE(std::filesystem::remove(path));
        REQUIRE((*buffer)->check_disk_deletion());
        CHECK((*buffer)->changed_on_disk());
        CHECK_FALSE((*buffer)->disk_verification());
    }
    SUBCASE("deletion before a watcher event") {
        REQUIRE(std::filesystem::remove(path));
        CHECK((*buffer)->changed_on_disk());
        CHECK_FALSE((*buffer)->disk_verification());
    }
    SUBCASE("file becomes a directory") {
        REQUIRE(std::filesystem::remove(path));
        REQUIRE(std::filesystem::create_directory(path));
        CHECK((*buffer)->changed_on_disk());
        CHECK_FALSE((*buffer)->disk_verification());
    }
    SUBCASE("explicit save establishes a new baseline") {
        REQUIRE((*buffer)->document().insert(8, "!"));
        REQUIRE((*buffer)->save());
        CHECK_FALSE((*buffer)->changed_on_disk());
        CHECK_FALSE((*buffer)->disk_verification());
    }
    CHECK(ticket->ready());
    guard.open();
    REQUIRE(checked_result.wait_for(3s) == std::future_status::ready);
    CHECK(saw_cancel);
}
