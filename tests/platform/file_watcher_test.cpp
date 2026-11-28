// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <chrono>
#include <algorithm>
#include <cstdlib>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#include "platform/file_watcher.hpp"
#include "platform/fs.hpp"
#include "platform/owned_process.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using Kind = platform::FileChange::Kind;
using namespace std::chrono_literals;

namespace {

// Уведомления из потока наблюдателя → ожидание в тесте.
struct Waiter {
    std::mutex m;
    std::condition_variable cv;
    int notified = 0;
    void notify() {
        const std::scoped_lock lock(m);
        ++notified;
        cv.notify_all();
    }
    bool wait() {
        std::unique_lock lock(m);
        return cv.wait_for(lock, 3s, [this] { return notified > 0; });
    }
};

// Изменения, пока не появится нужное (или таймаут).
std::vector<platform::FileChange> collect(platform::FileWatcher& w, Waiter& waiter, Kind kind, const std::string& name) {
    std::vector<platform::FileChange> all;
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < deadline) {
        for (auto& c : w.take_changes()) all.push_back(std::move(c));
        for (const auto& c : all)
            if (c.kind == kind && c.name == name) return all;
        std::unique_lock lock(waiter.m);
        waiter.cv.wait_for(lock, 50ms);
    }
    return all;
}

bool has(const std::vector<platform::FileChange>& changes, Kind kind, const std::string& name) {
    for (const auto& c : changes)
        if (c.kind == kind && c.name == name) return true;
    return false;
}

}  // namespace

TEST_CASE("file watcher: create, write, delete in a watched directory") {
    Waiter waiter;
    platform::FileWatcher w([&] { waiter.notify(); });
    REQUIRE(w.available());
    test::TempDir dir;
    REQUIRE(w.watch(dir.path()));
    REQUIRE(w.watch(dir.path()));  // повторно — без дублей
    CHECK(w.watched().size() == 1);
    CHECK_FALSE(w.watch(dir.path() / "missing"));

    std::ofstream(dir.path() / "a.txt") << "1";
    auto changes = collect(w, waiter, Kind::kModified, "a.txt");
    CHECK(has(changes, Kind::kCreated, "a.txt"));
    CHECK(has(changes, Kind::kModified, "a.txt"));
    CHECK(changes.front().dir == dir.path());
    // Очередь уже может быть видна до вызова notify() вне мьютекса наблюдателя.
    CHECK(waiter.wait());

    std::filesystem::rename(dir.path() / "a.txt", dir.path() / "b.txt");  // атомарное сохранение так и выглядит
    changes = collect(w, waiter, Kind::kCreated, "b.txt");
    CHECK(has(changes, Kind::kDeleted, "a.txt"));
    CHECK(has(changes, Kind::kCreated, "b.txt"));

    std::filesystem::remove(dir.path() / "b.txt");
    CHECK(has(collect(w, waiter, Kind::kDeleted, "b.txt"), Kind::kDeleted, "b.txt"));

    w.unwatch(dir.path());
    CHECK(w.watched().empty());
    std::ofstream(dir.path() / "c.txt") << "1";
    std::this_thread::sleep_for(200ms);
    CHECK(w.take_changes().empty());  // больше не следим
}

TEST_CASE("file watcher: existing files remain observable after atomic replacement") {
    const test::TempDir dir;
    const auto file = dir.path() / "file.txt";
    std::ofstream(file) << "old";
    Waiter waiter;
    platform::FileWatcher watcher([&] { waiter.notify(); });
    REQUIRE(watcher.available());
    REQUIRE(watcher.watch(dir.path()));
    std::ofstream(file) << "new";
    REQUIRE(has(collect(watcher, waiter, Kind::kModified, "file.txt"), Kind::kModified, "file.txt"));
    REQUIRE(fs::write_file_atomic(file, "replacement"));
    REQUIRE(has(collect(watcher, waiter, Kind::kCreated, "file.txt"), Kind::kCreated, "file.txt"));
    std::ofstream(file, std::ios::app) << "!";
    CHECK(has(collect(watcher, waiter, Kind::kModified, "file.txt"), Kind::kModified, "file.txt"));
}

#ifndef _WIN32
TEST_CASE("file watcher: renaming a watched directory reports its disappearance") {
    const test::TempDir root;
    const auto dir = root.path() / "watched";
    std::filesystem::create_directory(dir);
    Waiter waiter;
    platform::FileWatcher watcher([&] { waiter.notify(); });
    REQUIRE(watcher.available());
    REQUIRE(watcher.watch(dir));
    std::filesystem::rename(dir, root.path() / "moved");
    const auto changes = collect(watcher, waiter, Kind::kDeleted, "watched");
    REQUIRE(has(changes, Kind::kDeleted, "watched"));
    for (const auto& change : changes)
        if (change.name == "watched") CHECK(change.dir == root.path());
    watcher.unwatch(dir);
    CHECK(watcher.watched().empty());
}

TEST_CASE("file watcher: writing an existing file does not require listing its directory") {
    const test::TempDir dir;
    const auto file = dir.path() / "existing.txt";
    std::ofstream(file) << "before";
    Waiter waiter;
    platform::FileWatcher watcher([&] { waiter.notify(); });
    REQUIRE(watcher.available());
    REQUIRE(watcher.watch(dir.path()));
    std::filesystem::permissions(dir.path(), std::filesystem::perms::owner_write |
                                           std::filesystem::perms::owner_exec);
    std::ofstream(file) << "after";
    const auto changes = collect(watcher, waiter, Kind::kModified, "existing.txt");
    std::filesystem::permissions(dir.path(), std::filesystem::perms::owner_all);
    CHECK(has(changes, Kind::kModified, "existing.txt"));
    CHECK_FALSE(has(changes, Kind::kOverflow, ""));
}


#endif
