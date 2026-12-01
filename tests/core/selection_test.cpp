// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <algorithm>
#include <random>
#include <vector>

#include "core/selection.hpp"

using namespace b3ed;

namespace {

void check_invariants(const SelectionSet& s) {
    REQUIRE(s.size() >= 1);
    REQUIRE(s.primary_index() < s.size());
    for (std::size_t i = 1; i < s.size(); ++i) {
        const Selection& a = s[i - 1];
        const Selection& b = s[i];
        REQUIRE(a.start() <= b.start());
        REQUIRE(a.end() <= b.start());  // не пересекаются
        if (a.end() == b.start()) REQUIRE((!a.empty() && !b.empty()));  // касаются только непустые
    }
}

}  // namespace

TEST_CASE("selection: basics") {
    const auto s = Selection::range(5, 2);
    CHECK(s.start() == 2);
    CHECK(s.end() == 5);
    CHECK(s.reversed());
    CHECK(s.length() == 3);
    CHECK(Selection::caret(4).empty());
}

TEST_CASE("selection: map_offset") {
    const TextChange ins{5, 0, 3};
    CHECK(map_offset(4, ins, Bias::After) == 4);
    CHECK(map_offset(5, ins, Bias::Before) == 5);
    CHECK(map_offset(5, ins, Bias::After) == 8);
    CHECK(map_offset(6, ins, Bias::Before) == 9);

    const TextChange del{5, 3, 0};  // удаление [5, 8)
    CHECK(map_offset(5, del, Bias::After) == 5);
    CHECK(map_offset(6, del, Bias::After) == 5);
    CHECK(map_offset(8, del, Bias::Before) == 5);
    CHECK(map_offset(10, del, Bias::Before) == 7);

    const TextChange rep{5, 3, 1};  // замена [5, 8) на 1 байт
    CHECK(map_offset(6, rep, Bias::Before) == 5);
    CHECK(map_offset(6, rep, Bias::After) == 6);
    CHECK(map_offset(8, rep, Bias::Before) == 6);

    // Последовательность: +2 байта в начале, затем удаление [10, 12) в новых координатах.
    const TextChange seq[] = {{0, 0, 2}, {10, 2, 0}};
    CHECK(map_offset(7, seq, Bias::After) == 9);    // 7 → 9, левее удаления
    CHECK(map_offset(9, seq, Bias::After) == 10);   // 9 → 11, внутри удаления → его начало
    CHECK(map_offset(13, seq, Bias::After) == 13);  // 13 → 15 → 13
}

TEST_CASE("selection_set: normalization merges and tracks primary") {
    SelectionSet s({Selection::range(10, 12), Selection::caret(3), Selection::range(11, 15),
                    Selection::caret(3), Selection::range(20, 22), Selection::caret(22)},
                   2);
    check_invariants(s);
    REQUIRE(s.size() == 3);
    CHECK(s[0] == Selection::caret(3));
    CHECK(s[1].start() == 10);
    CHECK(s[1].end() == 15);
    CHECK(s.primary_index() == 1);  // основное было внутри склеенного
    CHECK(s[2].start() == 20);
    CHECK(s[2].end() == 22);  // каретка на границе поглощается

    SUBCASE("touching non-empty selections stay separate") {
        SelectionSet t({Selection::range(0, 2), Selection::range(2, 4)});
        CHECK(t.size() == 2);
    }
    SUBCASE("merged selection keeps direction of the primary part") {
        SelectionSet t({Selection::range(0, 5), Selection::range(8, 3)}, 1);
        REQUIRE(t.size() == 1);
        CHECK(t[0].reversed());
        CHECK(t[0].start() == 0);
        CHECK(t[0].end() == 8);
    }
    SUBCASE("empty vector becomes a caret at 0") {
        SelectionSet t(std::vector<Selection>{});
        CHECK(t.size() == 1);
        CHECK(t[0] == Selection::caret(0));
    }
}

TEST_CASE("selection_set: add, collapse, clamp") {
    SelectionSet s(Selection::caret(5));
    s.add(Selection::caret(1));
    CHECK(s.size() == 2);
    CHECK(s.primary() == Selection::caret(1));
    s.add(Selection::caret(5));  // дубликат склеивается, но основным становится он
    CHECK(s.size() == 2);
    CHECK(s.primary() == Selection::caret(5));
    s.collapse_to_primary();
    CHECK(s.size() == 1);
    CHECK(s.primary() == Selection::caret(5));

    SelectionSet c({Selection::caret(3), Selection::range(8, 20)});
    c.clamp(4);
    check_invariants(c);
    CHECK(c.size() == 2);
    CHECK(c[1] == Selection::caret(4));
}

TEST_CASE("selection_set: map_through edits") {
    SelectionSet s({Selection::caret(2), Selection::range(5, 8), Selection::caret(10)});
    const TextChange ins_at_selection_end{8, 0, 4};
    s.map_through(std::span(&ins_at_selection_end, 1));
    CHECK(s[1].start() == 5);
    CHECK(s[1].end() == 8);  // выделение не растёт от вставки на границе
    CHECK(s[2] == Selection::caret(14));

    const TextChange delete_all{0, 14, 0};
    s.map_through(std::span(&delete_all, 1));
    REQUIRE(s.size() == 1);  // всё схлопнулось в одну каретку
    CHECK(s[0] == Selection::caret(0));
}

TEST_CASE("selection_set: randomized invariants") {
    std::mt19937 rng(7);
    for (int round = 0; round < 200; ++round) {
        std::vector<Selection> v;
        const int n = 1 + static_cast<int>(rng() % 8);
        for (int i = 0; i < n; ++i) v.push_back(Selection::range(rng() % 50, rng() % 50));
        SelectionSet s(v, rng() % v.size());
        check_invariants(s);

        // Каждая исходная позиция покрыта каким-то выделением результата.
        for (const Selection& orig : v) {
            const bool covered = std::ranges::any_of(s, [&](const Selection& r) {
                return r.start() <= orig.start() && orig.end() <= r.end();
            });
            REQUIRE(covered);
        }

        const TextChange c{rng() % 50, rng() % 10, rng() % 10};
        s.map_through(std::span(&c, 1), rng() % 2 ? Bias::After : Bias::Before);
        check_invariants(s);
    }
}

TEST_CASE("selection_set: wrapped row side follows the head through normalization") {
    const Selection end{4, 8, Selection::kNoGoal, true};
    SelectionSet s({end, Selection::caret(8)}, 0);
    CHECK(s.primary() == end);
    s.collapse_to_primary();
    CHECK(s.primary().row_end);
    s.clamp(8);
    CHECK(s.primary().row_end);
    s.clamp(6);
    CHECK_FALSE(s.primary().row_end);

    SelectionSet merged({end, Selection::range(6, 12)}, 0);
    CHECK(merged.primary().head == 12);
    CHECK_FALSE(merged.primary().row_end);
    SelectionSet mapped(end);
    const TextChange insertion{0, 0, 1};
    mapped.map_through(std::span(&insertion, 1));
    CHECK(mapped.primary().head == 9);
    CHECK_FALSE(mapped.primary().row_end);
}
