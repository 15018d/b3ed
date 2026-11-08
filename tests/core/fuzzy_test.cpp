// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "core/fuzzy.hpp"

using namespace b3ed;

namespace {

int score(std::string_view q, std::string_view c) {
    const auto m = fuzzy_match(q, c);
    REQUIRE_MESSAGE(m, q << " should match " << c);
    return m->score;
}

// Лучший кандидат по оценке.
std::string best(std::string_view q, const std::vector<std::string>& candidates) {
    std::string top;
    int top_score = -1'000'000;
    for (const auto& c : candidates) {
        if (const auto m = fuzzy_match(q, c); m && m->score > top_score) {
            top_score = m->score;
            top = c;
        }
    }
    return top;
}

}  // namespace

TEST_CASE("fuzzy: subsequence, case-insensitive, unicode") {
    CHECK(fuzzy_match("dl", "Delete Line"));
    CHECK(fuzzy_match("DELETE", "delete line"));
    CHECK_FALSE(fuzzy_match("ld", "Delete")); // порядок важен (нет 'l' перед 'd'... "Delete" — d,e,l,e,t,e: l после d)
    CHECK_FALSE(fuzzy_match("xyz", "Delete Line"));
    CHECK_FALSE(fuzzy_match("long query", "short"));
    CHECK(fuzzy_match("", "anything")->score == 0);
    CHECK(fuzzy_match("пер", "Мягкий ПЕРЕНОС"));  // регистр кириллицы
}

TEST_CASE("fuzzy: positions point at matched characters") {
    const auto m = fuzzy_match("adnx", "Add Next Occurrence");
    REQUIRE(m);
    CHECK(m->positions == std::vector<std::size_t>{0, 1, 4, 6});  // «Ad» подряд, N — начало слова, x
    const auto u = fuzzy_match("пм", "Переход Мимо");
    REQUIRE(u);
    CHECK(u->positions == std::vector<std::size_t>{0, 15});  // байтовые смещения UTF-8
}

TEST_CASE("fuzzy: ranking prefers word starts and consecutive runs") {
    // Начало слов лучше, чем буквы в середине.
    CHECK(score("dl", "Delete Line") > score("dl", "Idle"));
    // Подряд идущие символы лучше разбросанных.
    CHECK(score("copy", "Copy") > score("copy", "Cursor Open Page Y"));
    const std::vector<std::string> commands = {"Duplicate Line",   "Delete Line",       "Delete Left",
                                               "Add Next Occurrence", "Toggle Word Wrap", "Undo",
                                               "Cursor Word Left", "Select All",        "Save"};
    CHECK(best("dupl", commands) == "Duplicate Line");
    CHECK(best("dell", commands) == "Delete Line");
    CHECK(best("wrap", commands) == "Toggle Word Wrap");
    CHECK(best("twr", commands) == "Toggle Word Wrap");
    CHECK(best("sa", commands) == "Save");         // сплошной префикс сильнее акронима
    CHECK(best("sal", commands) == "Select All");
    CHECK(best("save", commands) == "Save");
}

TEST_CASE("fuzzy: cheap prefilter never rejects a real match") {
    CHECK(fuzzy_may_match("gapp", "src/app/gui_app.cpp"));
    CHECK(fuzzy_may_match("GAPP", "src/app/gui_app.cpp"));
    CHECK_FALSE(fuzzy_may_match("zzz", "src/app/gui_app.cpp"));
    CHECK(fuzzy_may_match("", "x"));
    CHECK(fuzzy_may_match("Файл", "файл.txt"));  // не-ASCII — решает fuzzy_match
    for (const std::string_view c : {"Select All", "Toggle Word Wrap", "README.md", "a/b/c.txt"})
        for (const std::string_view q : {"sa", "twr", "rd", "abc", "q", "ALL"})
            if (fuzzy_match(q, c)) CHECK(fuzzy_may_match(q, c));
}
