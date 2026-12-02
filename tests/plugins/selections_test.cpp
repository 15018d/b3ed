// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>
#include <algorithm>
#include "plugins/selections.hpp"

using namespace b3ed;
namespace {
json::Value snapshot(const SelectionSet* selections) {
    json::Object context;
    plugins::set_selection_context(context, selections);
    return context;
}
}

TEST_CASE("plugin selections preserve caret direction and primary identity") {
    const SelectionSet selections({Selection::caret(0), Selection::range(8, 4)}, 1);
    const auto context = snapshot(&selections);
    const auto expected = json::parse(R"({"selections":[
        {"start":0,"finish":0,"anchor":0,"head":0,"primary":false},
        {"start":4,"finish":8,"anchor":8,"head":4,"primary":true}],"selections_truncated":false})");
    REQUIRE(expected);
    CHECK(context == *expected);
    CHECK(plugins::selections_match(context, selections));
    CHECK_FALSE(plugins::selections_match(context, SelectionSet({Selection::caret(0), Selection::range(4, 8)}, 1)));
    CHECK_FALSE(plugins::selections_match(context, SelectionSet({Selection::caret(0), Selection::range(8, 4)}, 0)));
    const auto empty_view = json::parse(R"({"selections":[],"selections_truncated":false})");
    REQUIRE(empty_view);
    CHECK(snapshot(nullptr) == *empty_view);
}

TEST_CASE("plugin selections keep the primary within the snapshot limit in document order") {
    std::vector<Selection> carets;
    for (std::size_t i = 0; i < 1024; ++i) carets.push_back(Selection::caret(i * 2));
    const SelectionSet exact(carets, 1023);
    const auto full = snapshot(&exact);
    CHECK(plugins::selections_match(full, exact));
    carets.push_back(Selection::caret(2048));
    carets.push_back(Selection::caret(2050));
    for (const std::size_t primary : {0U, 1023U, 1024U, 1025U}) {
        CAPTURE(primary);
        const SelectionSet many(carets, primary);
        const auto context = snapshot(&many);
        REQUIRE(context.find("selections_truncated")->as_bool() == true);
        const auto& items = *context.find("selections")->as_array();
        REQUIRE(items.size() == 1024);
        std::vector<Selection> visible;
        std::size_t marked = 0;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto offset = items[i].find("head")->as_integer();
            REQUIRE(offset);
            visible.push_back(Selection::caret(static_cast<std::size_t>(*offset)));
            if (items[i].find("primary")->as_bool() == true) {
                CHECK(visible.back() == many.primary());
                ++marked;
            }
            if (i < 1023 || primary < 1024) CHECK(visible.back() == carets[i]);
        }
        CHECK(marked == 1);
        CHECK_FALSE(plugins::selections_match(context, many));
        CHECK_FALSE(plugins::selections_match(context, SelectionSet(visible, std::min(primary, items.size() - 1))));
    }
}
