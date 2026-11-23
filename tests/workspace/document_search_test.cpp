// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Настоящие работники: замена запроса не ждёт старого и не возвращает его результат.
#include "workspace/document_search.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <condition_variable>
#include <thread>

#include "core/document.hpp"
#include "workspace/project_search.hpp"
using namespace b3ed;
using namespace std::chrono_literals;
namespace {
std::optional<DocumentSearch::Reply> wait_reply(DocumentSearch& search) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (auto reply = search.take()) return reply;
        std::this_thread::sleep_for(2ms);
    }
    return std::nullopt;
}
// Удерживаем уведомление первого работника. Проверяем отсутствие join/fanout без
// гонки с быстрым поиском; аварийный срок освобождает его и при неудачной проверке.
struct Gate {
    std::mutex mutex;
    std::condition_variable cv;
    std::atomic<unsigned> calls = 0;
    bool entered = false;
    bool returned = false;
    bool released = false;
    void notify() {
        if (calls.fetch_add(1) != 0) return;
        std::unique_lock lock(mutex);
        entered = true;
        cv.notify_all();
        cv.wait(lock, [this] { return released; });
    }
    void release_when_returned() {
        std::unique_lock lock(mutex);
        cv.wait_for(lock, 5s, [this] { return returned; });
        released = true;
        cv.notify_all();
    }
    void wait_entered() {
        std::unique_lock lock(mutex);
        REQUIRE(cv.wait_for(lock, 5s, [this] { return entered; }));
    }
    void acknowledge() {
        const std::scoped_lock lock(mutex);
        CHECK_FALSE(released);
        CHECK(calls.load() == 1);
        returned = true;
        cv.notify_all();
    }
};
}  // namespace
TEST_CASE("document search: modes, snapshots, limits, invalid regex and recovery") {
    Document doc("ab ab ab", LineEnding::LF);
    const auto snapshot = doc.snapshot();
    REQUIRE(doc.insert(0, "new "));
    DocumentSearch search(nullptr);
    auto generation =
        search.start({{.pattern = "ab"}, snapshot, DocumentSearch::Mode::kHighlights, 0, 2});
    auto reply = wait_reply(search);
    REQUIRE(reply);
    REQUIRE_FALSE(reply->error);
    CHECK(reply->generation == generation);
    CHECK(reply->matches == std::vector<TextRange>{{0, 2}, {3, 5}});
    CHECK(reply->truncated);
    search.start({{.pattern = "ab"}, snapshot, DocumentSearch::Mode::kNext, 2});
    reply = wait_reply(search);
    REQUIRE(reply);
    CHECK(reply->selected == TextRange{3, 5});
    search.start({{.pattern = "ab"}, snapshot, DocumentSearch::Mode::kPrevious, 0});
    reply = wait_reply(search);
    REQUIRE(reply);
    CHECK(reply->selected == TextRange{6, 8});
    search.start({{.pattern = "(", .regex = true}, snapshot});
    reply = wait_reply(search);
    REQUIRE(reply);
    CHECK(reply->error.has_value());
    generation =
        search.start({{.pattern = "new"}, doc.snapshot(), DocumentSearch::Mode::kSelections});
    reply = wait_reply(search);
    REQUIRE(reply);
    CHECK_FALSE(reply->error);
    CHECK(reply->generation == generation);
    CHECK(reply->matches == std::vector<TextRange>{{0, 3}});
}
TEST_CASE("document search: replacement and cancel return while the old worker is held") {
    const Document doc("first latest", LineEnding::LF);
    Gate gate;
    DocumentSearch search([&] { gate.notify(); });
    std::jthread release([&] { gate.release_when_returned(); });
    search.start({{.pattern = "first"}, doc.snapshot()});
    gate.wait_entered();
    search.cancel();
    CHECK_FALSE(search.take());
    std::uint64_t latest = 0;
    for (int i = 0; i < 100; ++i) latest = search.start({{.pattern = "latest"}, doc.snapshot()});
    gate.acknowledge();
    const auto reply = wait_reply(search);
    REQUIRE(reply);
    CHECK_FALSE(reply->error);
    CHECK(reply->generation == latest);
    CHECK(reply->matches == std::vector<TextRange>{{6, 12}});
    search.cancel();
    CHECK_FALSE(search.take());
}
TEST_CASE("project search: replacement and cancel return while the old worker is held") {
    const Document doc("first latest", LineEnding::LF);
    Gate gate;
    ProjectSearch search([&] { gate.notify(); });
    std::jthread release([&] { gate.release_when_returned(); });
    auto finder = Finder::create({.pattern = "first"});
    REQUIRE(finder);
    search.start(std::move(*finder), {}, {{"source", doc.snapshot()}});
    gate.wait_entered();
    search.cancel();
    CHECK_FALSE(search.running());
    CHECK(search.take().empty());
    for (int i = 0; i < 100; ++i) {
        finder = Finder::create({.pattern = "latest"});
        REQUIRE(finder);
        search.start(std::move(*finder), {}, {{"source", doc.snapshot()}});
    }
    gate.acknowledge();
    ProjectSearch::Stats stats;
    std::vector<FileHits> hits;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!stats.done && std::chrono::steady_clock::now() < deadline) {
        for (auto& entry : search.take(&stats)) hits.push_back(std::move(entry));
        std::this_thread::sleep_for(2ms);
    }
    REQUIRE(stats.done);
    CHECK_FALSE(search.running());
    REQUIRE(hits.size() == 1);
    REQUIRE(hits[0].hits.size() == 1);
    CHECK(hits[0].hits[0].column == 6);
    CHECK(stats.hits == 1);
    CHECK(stats.files_searched == 1);
}
