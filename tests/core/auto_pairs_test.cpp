// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <array>
#include <vector>

#include "core/document.hpp"
#include "core/editing.hpp"

using namespace b3ed;

namespace {
void insert_pair(Document& doc, std::size_t offset = 0) {
    const std::array pairs{AutoPair{offset, offset + 1}};
    REQUIRE(doc.insert(offset, "()", {.auto_pairs = pairs}));
}
}

TEST_CASE("auto pairs: document edits move endpoints and undo restores their ownership") {
    Document doc;
    insert_pair(doc);
    REQUIRE(doc.auto_pairs().at_closer(1));
    REQUIRE(doc.insert(1, "α"));
    REQUIRE(doc.auto_pairs().at_closer(3));
    REQUIRE(doc.insert(0, "prefix"));
    const auto* moved = doc.auto_pairs().at_closer(9);
    REQUIRE(moved); CHECK(moved->open == 6);
    REQUIRE(doc.erase(6, 1));
    CHECK(doc.auto_pairs().all().empty());
    REQUIRE(doc.undo()); REQUIRE(doc.auto_pairs().at_closer(9));
    REQUIRE(doc.redo()); CHECK(doc.auto_pairs().all().empty());
    REQUIRE(doc.undo()); REQUIRE(doc.undo()); REQUIRE(doc.undo());
    REQUIRE(doc.auto_pairs().at_closer(1));
    REQUIRE(doc.undo()); CHECK(doc.auto_pairs().all().empty());
    REQUIRE(doc.redo()); REQUIRE(doc.auto_pairs().at_closer(1));
}

TEST_CASE("auto pairs: literal brackets, invalid metadata and read-only failures are inert") {
    Document doc("()");
    CHECK(doc.auto_pairs().all().empty());
    const std::array invalid{AutoPair{0, 20}, AutoPair{2, 1}, AutoPair{0, 2}, AutoPair{1, 2}};
    REQUIRE(doc.insert(2, "x", {.auto_pairs = invalid}));
    CHECK(doc.auto_pairs().all().empty());
    insert_pair(doc, 3);
    const auto version = doc.version();
    doc.set_read_only(true);
    CHECK_FALSE(doc.erase(3, 1)); CHECK(doc.version() == version);
    REQUIRE(doc.auto_pairs().at_closer(4));
    CHECK_FALSE(doc.undo()); REQUIRE(doc.auto_pairs().at_closer(4));
}

TEST_CASE("auto pairs: grouped typing and branching history restore the correct endpoints") {
    Document doc;
    insert_pair(doc);
    SelectionSet sels(Selection::caret(1));
    REQUIRE(editing::insert_text(doc, sels, "a"));
    REQUIRE(editing::insert_text(doc, sels, "b"));
    REQUIRE(doc.auto_pairs().at_closer(3));
    REQUIRE(editing::undo(doc, sels));
    REQUIRE(doc.auto_pairs().at_closer(1));
    REQUIRE(editing::insert_text(doc, sels, "c"));
    CHECK_FALSE(doc.can_redo());
    CHECK(doc.text().text() == "(c)");
    REQUIRE(doc.auto_pairs().at_closer(2));
}

TEST_CASE("auto pairs: nested pairs survive inner edits and lose only replaced endpoints") {
    Document doc;
    insert_pair(doc);
    insert_pair(doc, 1);
    REQUIRE(doc.auto_pairs().all().size() == 2);
    REQUIRE(doc.auto_pairs().at_closer(2)); REQUIRE(doc.auto_pairs().at_closer(3));
    REQUIRE(doc.erase(1, 2));
    REQUIRE(doc.auto_pairs().all().size() == 1);
    REQUIRE(doc.auto_pairs().at_closer(1));
    REQUIRE(doc.undo()); CHECK(doc.auto_pairs().all().size() == 2);
}

TEST_CASE("auto pairs: expired metadata leaves text history usable") {
    Document doc;
    insert_pair(doc);
    for (std::size_t i = 0; i < AutoPairs::kMaxStates + 1; ++i) REQUIRE(doc.insert(1, "x"));
    REQUIRE(doc.auto_pairs().at_closer(AutoPairs::kMaxStates + 2));
    for (std::size_t i = 0; i < AutoPairs::kMaxStates + 1; ++i) REQUIRE(doc.undo());
    CHECK(doc.text().text() == "()"); CHECK(doc.auto_pairs().all().empty());
    REQUIRE(doc.redo()); CHECK(doc.text().text() == "(x)");
}

TEST_CASE("auto pairs: limits bound active markers and cached history") {
    AutoPairs tracker;
    std::vector<AutoPair> pairs;
    for (std::size_t i = 0; i < AutoPairs::kMaxPairs; ++i) pairs.push_back({i * 2, i * 2 + 1});
    tracker.edit({}, pairs, 1);
    CHECK_FALSE(tracker.can_add(1));
    const std::array extra{AutoPair{10000, 10001}};
    tracker.edit({}, extra, 2);
    CHECK(tracker.all().size() == AutoPairs::kMaxPairs);
    for (HistoryState state = 3; state <= 8; ++state) tracker.edit({}, {}, state);
    tracker.restore(1); CHECK(tracker.all().empty());
    tracker.restore(8); CHECK(tracker.all().size() == AutoPairs::kMaxPairs);
}
