// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/file_index.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <condition_variable>
#include <mutex>

#include "platform/fs.hpp"

using namespace b3ed;
using namespace std::chrono_literals;

namespace {
// Первый результат готов сразу; следующие обходы удерживаем до явного разрешения.
// Деструктор снимает задержку и при неудачном REQUIRE, до остановки работника.
struct DelayedIndex {
    std::mutex mutex;
    std::condition_variable condition;
    std::size_t scans = 0;
    bool released = false;
    FileIndex index;

    DelayedIndex()
        : index(
              [this] {
                  const std::scoped_lock lock(mutex);
                  condition.notify_all();
              },
              [this](const auto& root, const auto&, const auto&, bool& truncated) {
                  std::unique_lock lock(mutex);
                  ++scans;
                  condition.notify_all();
                  if (scans > 1) condition.wait(lock, [this] { return released; });
                  truncated = scans == 1;
                  return std::vector<std::string>{fs::to_utf8(root.filename()) + ".txt"};
              }) {}
    ~DelayedIndex() { release(); }

    void release() {
        const std::scoped_lock lock(mutex);
        released = true;
        condition.notify_all();
    }
    bool ready() {
        std::unique_lock lock(mutex);
        return condition.wait_for(lock, 3s, [this] { return index.poll(); });
    }
    bool scanning() {
        std::unique_lock lock(mutex);
        return condition.wait_for(lock, 3s, [this] { return scans > 1; });
    }
};
}  // namespace

TEST_CASE("file index: rebuilding invalidates published paths and truncation immediately") {
    DelayedIndex fixture;
    fixture.index.rebuild("first", {});
    REQUIRE(fixture.ready());
    CHECK(fixture.index.files() == std::vector<std::string>{"first.txt"});
    CHECK(fixture.index.truncated());
    std::filesystem::path root = "first";
    FileFilter filter;
    SUBCASE("switching folders cannot rebase the old paths onto the new root") {
        root = "second";
    }
    SUBCASE("changing exclusions cannot offer files from the previous filter") {
        filter.file_exclude = {"first.txt"};
    }
    SUBCASE("refreshing the same folder cannot offer deleted or newly ignored files") {}
    fixture.index.rebuild(root, filter);
    CHECK(fixture.index.root() == root);
    CHECK(fixture.index.files().empty());
    CHECK_FALSE(fixture.index.truncated());
    CHECK(fixture.index.scanning());
    REQUIRE(fixture.scanning());
    fixture.release();
    REQUIRE(fixture.ready());
    CHECK(fixture.index.files() == std::vector<std::string>{fs::to_utf8(root) + ".txt"});
    CHECK_FALSE(fixture.index.truncated());
    CHECK_FALSE(fixture.index.scanning());
}

TEST_CASE("file index: closing and reopening a project drops pending and obsolete results") {
    DelayedIndex fixture;
    fixture.index.rebuild("first", {});
    REQUIRE(fixture.ready());
    fixture.index.rebuild("blocked", {});
    REQUIRE(fixture.scanning());
    fixture.index.rebuild("superseded", {});
    fixture.index.rebuild({}, {});
    CHECK(fixture.index.root().empty());
    CHECK(fixture.index.files().empty());
    CHECK_FALSE(fixture.index.truncated());
    CHECK_FALSE(fixture.index.scanning());
    CHECK_FALSE(fixture.index.poll());
    fixture.index.rebuild("latest", {});
    fixture.release();
    REQUIRE(fixture.ready());
    CHECK(fixture.index.root() == std::filesystem::path("latest"));
    CHECK(fixture.index.files() == std::vector<std::string>{"latest.txt"});
    CHECK_FALSE(fixture.index.truncated());
    const std::scoped_lock lock(fixture.mutex);
    CHECK(fixture.scans == 3);
}
