// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/navigation_history.hpp"

#include <doctest/doctest.h>

#include "core/document.hpp"

using namespace b3ed;

namespace {
NavigationPoint point(std::uint64_t buffer, std::size_t offset = 0) {
    NavigationPoint result;
    result.buffer = buffer;
    result.view = buffer;
    result.selections = SelectionSet(Selection::caret(offset));
    return result;
}
}  // namespace

TEST_CASE("navigation history: back and forward retain the actual departure position") {
    NavigationHistory history;
    CHECK_FALSE(history.neighbor(false));
    CHECK_FALSE(history.neighbor(true));
    history.record(point(1, 3), point(2, 7));
    REQUIRE(history.neighbor(false));
    const auto back = *history.neighbor(false);
    CHECK(history.at(back).selections.primary().head == 3);
    history.commit(back, point(2, 12), history.at(back));
    CHECK_FALSE(history.neighbor(false));
    REQUIRE(history.neighbor(true));
    CHECK(history.at(*history.neighbor(true)).selections.primary().head == 12);
    history.commit(*history.neighbor(true), point(1, 4), point(2, 12));
    REQUIRE(history.neighbor(false));
    CHECK(history.at(*history.neighbor(false)).selections.primary().head == 4);
}

TEST_CASE("navigation history: a new jump after back drops the forward branch") {
    NavigationHistory history;
    history.record(point(1), point(2));
    history.record(point(2, 3), point(3));
    REQUIRE(history.neighbor(false));
    history.commit(*history.neighbor(false), point(3), point(2, 3));
    history.record(point(2, 5), point(4));
    CHECK(history.size() == 3);
    CHECK_FALSE(history.neighbor(true));
    REQUIRE(history.neighbor(false));
    CHECK(history.at(*history.neighbor(false)).buffer == 2);
    CHECK(history.at(*history.neighbor(false)).selections.primary().head == 5);
}

TEST_CASE("navigation history: cancelled or no-op jumps do not change the forward branch") {
    NavigationHistory history;
    history.record(point(1), point(2));
    history.commit(0, point(2), point(1));
    history.record(point(1), point(1));
    CHECK(history.size() == 2);
    REQUIRE(history.neighbor(true));
    CHECK(history.at(*history.neighbor(true)).buffer == 2);
    auto with_goal = point(1);
    with_goal.selections = SelectionSet({0, 0, 42});
    CHECK(same_navigation_place(with_goal, point(1)));
}

TEST_CASE("navigation history: tab changes preserve the previous jump as an earlier stop") {
    NavigationHistory history;
    history.record(point(1), point(2));
    history.record(point(3), point(4));
    CHECK(history.size() == 4);
    REQUIRE(history.neighbor(false));
    CHECK(history.at(*history.neighbor(false)).buffer == 3);
}

TEST_CASE("navigation history: unavailable entries can be discarded without moving the cursor") {
    NavigationHistory history;
    history.record(point(1), point(2));
    history.record(point(2), point(3));
    history.discard(1);
    REQUIRE(history.neighbor(false));
    CHECK(history.at(*history.neighbor(false)).buffer == 1);
    history.commit(0, std::nullopt, point(1));
    history.discard(1);
    CHECK_FALSE(history.neighbor(true));
    CHECK(history.size() == 1);
    history.discard(99);
    history.discard(0);
    CHECK(history.size() == 0);
    CHECK_FALSE(history.neighbor(false));
    history.record(point(4), point(5));
    history.clear();
    CHECK_FALSE(history.neighbor(true));
}

TEST_CASE("navigation history: the oldest locations are evicted at the limit") {
    NavigationHistory history;
    for (std::uint64_t i = 1; i < 500; ++i) history.record(point(i), point(i + 1));
    CHECK(history.size() == NavigationHistory::kLimit);
    CHECK(history.at(0).buffer == 301);
    CHECK(history.at(history.size() - 1).buffer == 500);
}

TEST_CASE("navigation history: all selections follow edits, undo and redo in inactive documents") {
    NavigationHistory history;
    Document document("é one\n😀 two\n");
    auto source = point(1);
    source.selections = SelectionSet({Selection::range(5, 3), Selection::caret(11)}, 1);
    source.remember_positions(document.text());
    history.record(source, point(2));
    const auto connection = document.on_change().connect(
        [&](const DocumentChange& change) { history.rebase(1, change.changes, change.after); });
    REQUIRE(document.insert(0, "header\n"));
    auto selection = history.at(0).selections;
    CHECK(selection.primary_index() == 1);
    CHECK(selection[0].anchor == 12);
    CHECK(selection[0].head == 10);
    CHECK(selection[1].head == 18);
    CHECK(history.at(0).positions[0].anchor.line == 1);
    REQUIRE(document.undo());
    CHECK(history.at(0).selections == source.selections);
    REQUIRE(document.redo());
    CHECK(history.at(0).selections == selection);
    CHECK(history.at(1).selections.primary().head == 0);
}

TEST_CASE("navigation history: reopening restores lines, selections and UTF-8 boundaries") {
    NavigationHistory history;
    const PieceTree old("abc\nlong word\n");
    auto source = point(1);
    source.path = "a.c";
    source.selections = SelectionSet({Selection::range(7, 5), Selection::caret(old.size())}, 1);
    source.remember_positions(old);
    source.scroll_row = 4;
    history.record(source, point(2));
    const PieceTree fresh("é\nx\n");
    history.rebind(1, 3, fresh);
    const auto& restored = history.at(0);
    CHECK(restored.buffer == 3);
    CHECK(restored.view == 0);
    CHECK(restored.scroll_row == 4);
    CHECK(restored.selections.primary().head == fresh.size());
    CHECK(restored.selections[0].head == fresh.line_end(1));
    NavigationPoint boundary;
    boundary.positions = {{{0, 1}, {0, 1}}};
    boundary.restore_positions(fresh);
    CHECK(boundary.selections.primary().head == 0);
}

TEST_CASE("navigation history: saved and relocated paths follow both open and closed files") {
    NavigationHistory history;
    auto source = point(1);
    source.path = std::filesystem::path("project") / "src" / "a.c";
    history.record(source, point(2));
    history.relocate("project", "moved");
    REQUIRE(history.at(0).path);
    CHECK(*history.at(0).path == std::filesystem::path("moved") / "src" / "a.c");
    history.set_path(1, std::filesystem::path("new.c"));
    CHECK(history.at(0).path == std::filesystem::path("new.c"));
    CHECK_FALSE(history.at(1).path);
}
