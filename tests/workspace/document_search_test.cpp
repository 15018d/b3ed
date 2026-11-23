// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Настоящие работники: замена запроса не ждёт старого и не возвращает его результат.
#include "workspace/document_search.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <condition_variable>
#include <thread>

#include "core/document.hpp"
#include "core/editing.hpp"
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

TEST_CASE("document search: replacement plans retain full regex context and commit in one undo") {
    Document doc("foobar foobar", LineEnding::LF);
    DocumentSearch search(nullptr);
    DocumentSearch::Request request{{.pattern = "foo(?=(bar))", .regex = true},
                                    doc.snapshot(),
                                    DocumentSearch::Mode::kReplaceNext};
    request.replacement = "$1";
    request.selection = {0, 3};
    search.start(request);
    auto reply = wait_reply(search);
    REQUIRE(reply);
    REQUIRE_FALSE(reply->error);
    REQUIRE(reply->edits.size() == 1);
    CHECK(reply->edits.front() == TextReplacement{{0, 3}, "bar"});
    SelectionSet selections(Selection::range(0, 3));
    REQUIRE(apply_selected_replacement(doc, selections, reply->edits.front()));
    CHECK(doc.text().text() == "barbar foobar");
    CHECK(selections.primary() == Selection::caret(3));
    REQUIRE(editing::undo(doc, selections));
    CHECK(doc.text().text() == "foobar foobar");
    CHECK(selections.primary() == Selection::range(0, 3));
    request.selection = {0, 2};
    search.start(request);
    reply = wait_reply(search);
    REQUIRE(reply);
    CHECK_FALSE(reply->error);
    CHECK(reply->edits.empty());
    request.mode = DocumentSearch::Mode::kReplaceAll;
    search.start(request);
    reply = wait_reply(search);
    REQUIRE(reply);
    REQUIRE_FALSE(reply->error);
    REQUIRE(reply->edits.size() == 2);
    REQUIRE(apply_replacements(doc, selections, reply->edits));
    CHECK(doc.text().text() == "barbar barbar");
    REQUIRE(editing::undo(doc, selections));
    CHECK(doc.text().text() == "foobar foobar");
}

TEST_CASE("document search: excessive replacement plans are rejected without truncating the edit") {
    const Document doc(std::string(DocumentSearch::kMaxReplacements + 1, 'a'), LineEnding::LF);
    DocumentSearch search(nullptr);
    DocumentSearch::Request request{
        {.pattern = "a"}, doc.snapshot(), DocumentSearch::Mode::kReplaceAll};
    request.replacement = "X";
    search.start(request);
    auto reply = wait_reply(search);
    REQUIRE(reply);
    CHECK(reply->error.has_value());
    CHECK(reply->edits.empty());
    request.query.pattern = "a+";
    request.query.regex = true;
    request.replacement = std::string(400, 'X') + "$0";
    search.start(request);
    reply = wait_reply(search);
    REQUIRE(reply);
    REQUIRE_FALSE(reply->error);
    REQUIRE(reply->edits.size() == 1);
    CHECK(reply->edits.front().text.size() == doc.text().size() + 400);
    CHECK_FALSE(doc.can_undo());
}

TEST_CASE("document search: cancelled replacement plans cannot escape the ready queue") {
    const Document doc("a a", LineEnding::LF);
    Gate gate;
    DocumentSearch search([&] { gate.notify(); });
    std::jthread release([&] { gate.release_when_returned(); });
    DocumentSearch::Request request{
        {.pattern = "a"}, doc.snapshot(), DocumentSearch::Mode::kReplaceAll};
    request.replacement = "old";
    search.start(request);
    gate.wait_entered();
    search.cancel();
    CHECK_FALSE(search.take());
    request.replacement = "new";
    const auto latest = search.start(request);
    gate.acknowledge();
    const auto reply = wait_reply(search);
    REQUIRE(reply);
    CHECK(reply->generation == latest);
    REQUIRE_FALSE(reply->error);
    REQUIRE(reply->edits.size() == 2);
    CHECK(reply->edits.front().text == "new");
    CHECK(doc.text().text() == "a a");
    CHECK_FALSE(doc.can_undo());
}
