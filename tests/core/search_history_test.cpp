// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "core/search_history.hpp"

#include <doctest/doctest.h>

#include "core/document.hpp"
#include "core/editing.hpp"
#include "core/find_scope.hpp"
using namespace b3ed;
TEST_CASE("search history: MRU deduplicates complete queries and bounds retained input") {
    RecentSearchInputs<FindQuery> history;
    CHECK_FALSE(history.remember({""}));
    REQUIRE(history.remember({"foo"}));
    REQUIRE(history.remember({"bar", true, true, false}));
    REQUIRE(history.remember({"foo"}));
    CHECK(history.entries().front() == FindQuery{"foo"});
    CHECK(history.entries().size() == 2);
    REQUIRE(history.remember({"foo", true}));
    CHECK(history.entries().size() == 3);
    CHECK_FALSE(history.remember({std::string(4097, 'x')}));
    for (int i = 0; i < 60; ++i) history.remember({std::to_string(i)});
    CHECK(history.entries().size() == 50);
    CHECK(history.entries().front().pattern == "59");
    CHECK(history.entries().back().pattern == "10");
    RecentSearchInputs<std::string> replacements;
    REQUIRE(replacements.remember(""));
    CHECK(replacements.entries() == std::vector<std::string>{""});
}
TEST_CASE("search history: browsing restores drafts, flags and edits without recording prefixes") {
    RecentSearchInputs<FindQuery> history;
    history.remember({"old", true});
    history.remember({"latest", false, true});
    const FindQuery draft{"черновик", false, false, true};
    CHECK(history.step(-1, draft) == FindQuery{"latest", false, true});
    CHECK(history.step(-1, {"latest", false, true}) == FindQuery{"old", true});
    CHECK(history.step(1, {"old", true}) == FindQuery{"latest", false, true});
    CHECK(history.step(1, {"latest", false, true}) == draft);
    CHECK_FALSE(history.step(1, draft));
    history.step(-1, draft);
    CHECK_FALSE(history.step(1, {"edited", true}));
    CHECK(history.step(-1, {"edited", true}) == FindQuery{"latest", false, true});
    CHECK(history.step(1, {"latest", false, true}) == FindQuery{"edited", true});
    CHECK(history.entries().size() == 2);
}
TEST_CASE("find scope: regions normalize and empty markers survive deletion and undo") {
    Document doc("left abc right\nlast xyz tail");
    FindScope scope({{5, 8}, {4, 6}, {19, 22}});
    CHECK(scope.ranges() == std::vector<TextRange>{{4, 8}, {19, 22}});
    auto connection =
        doc.on_change().connect([&](const DocumentChange& c) { scope.map(c.changes); });
    REQUIRE(doc.replace(4, 4, "Q"));
    CHECK(scope.ranges() == std::vector<TextRange>{{4, 5}, {16, 19}});
    REQUIRE(doc.undo());
    CHECK(scope.ranges() == std::vector<TextRange>{{4, 8}, {19, 22}});
    REQUIRE(doc.erase(4, 4));
    CHECK(scope.ranges().front() == TextRange{4, 4});
    REQUIRE(doc.undo());
    CHECK(scope.ranges().front() == TextRange{4, 8});
    REQUIRE(doc.redo());
    CHECK(scope.ranges().front() == TextRange{4, 4});
    FindScope only({{0, doc.text().size()}});
    auto other = doc.on_change().connect([&](const DocumentChange& c) { only.map(c.changes); });
    REQUIRE(doc.erase(0, doc.text().size()));
    CHECK_FALSE(only.has_text());
    CHECK(only.ranges() == std::vector<TextRange>{{0, 0}});
    REQUIRE(doc.undo());
    CHECK(only.has_text());
}
TEST_CASE("find scope: boundary inserts and mixed batch edits preserve the selected text") {
    Document doc("ab XX cd YY ef");
    FindScope scope({{3, 5}, {9, 11}});
    auto connection =
        doc.on_change().connect([&](const DocumentChange& c) { scope.map(c.changes); });
    const std::vector<TextEdit> edits{{3, 2, "longer"}, {9, 2, "Z"}};
    REQUIRE(doc.apply(edits));
    CHECK(scope.ranges() == std::vector<TextRange>{{3, 9}, {13, 14}});
    REQUIRE(doc.undo());
    CHECK(scope.ranges() == std::vector<TextRange>{{3, 5}, {9, 11}});
    REQUIRE(doc.insert(3, "α"));
    CHECK(scope.ranges().front() == TextRange{3, 7});
    REQUIRE(doc.undo());
    CHECK(scope.ranges().front() == TextRange{3, 5});
}

TEST_CASE("find scope: rewriting the surrounding document leaves an empty restricted region") {
    FindScope scope({{5, 8}});
    scope.map(std::array{TextChange{0, 20, 100}});
    CHECK_FALSE(scope.has_text());
    CHECK(scope.ranges() == std::vector<TextRange>{{100, 100}});
    FindScope prefix({{5, 12}});
    prefix.map(std::array{TextChange{0, 8, 20}});
    CHECK(prefix.ranges() == std::vector<TextRange>{{20, 24}});
}
