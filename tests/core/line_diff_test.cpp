// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <random>
#include <string>
#include <vector>

#include "core/line_diff.hpp"

using namespace b3ed;
using K = LineChange::Kind;

namespace {

std::vector<std::string> lines_of(const std::string& s) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (;;) {
        const auto nl = s.find('\n', start);
        if (nl == std::string::npos) {
            out.push_back(s.substr(start));
            return out;
        }
        out.push_back(s.substr(start, nl - start));
        start = nl + 1;
    }
}

// Применить куски к base в обратную сторону: из current восстановить base (проверка отката).
std::string revert_all(const std::string& base, const std::string& current, const std::vector<LineChange>& changes) {
    auto b = lines_of(base);
    auto c = lines_of(current);
    for (auto it = changes.rbegin(); it != changes.rend(); ++it) {
        c.erase(c.begin() + static_cast<long>(it->line), c.begin() + static_cast<long>(it->line + it->count));
        c.insert(c.begin() + static_cast<long>(it->line), b.begin() + static_cast<long>(it->base_line),
                 b.begin() + static_cast<long>(it->base_line + it->base_count));
    }
    std::string out;
    for (std::size_t i = 0; i < c.size(); ++i) out += (i ? "\n" : "") + c[i];
    return out;
}

}  // namespace

TEST_CASE("line diff: added, modified, deleted") {
    CHECK(diff_lines("a\nb\nc", "a\nb\nc").empty());
    CHECK(diff_lines("a\nc", "a\nb\nc") == std::vector<LineChange>{{K::kAdded, 1, 1, 1, 0}});
    CHECK(diff_lines("a\nb\nc", "a\nc") == std::vector<LineChange>{{K::kDeleted, 1, 0, 1, 1}});
    CHECK(diff_lines("a\nb\nc", "a\nB\nc") == std::vector<LineChange>{{K::kModified, 1, 1, 1, 1}});
    CHECK(diff_lines("a", "a\nx\ny") == std::vector<LineChange>{{K::kAdded, 1, 2, 1, 0}});
    CHECK(diff_lines("x\na\nb", "a\nb") == std::vector<LineChange>{{K::kDeleted, 0, 0, 0, 1}});
    // Два независимых куска.
    const auto two = diff_lines("1\n2\n3\n4\n5\n6", "1\nX\n3\n4\n5\n6\n7");
    REQUIRE(two.size() == 2);
    CHECK(two[0] == LineChange{K::kModified, 1, 1, 1, 1});
    CHECK(two[1] == LineChange{K::kAdded, 6, 1, 6, 0});
}

TEST_CASE("line diff: random edits are reverted exactly by the hunks") {
    std::mt19937 rng(7);
    for (int round = 0; round < 300; ++round) {
        std::vector<std::string> base;
        const int n = static_cast<int>(rng() % 40);
        for (int i = 0; i < n; ++i) base.push_back(std::string(1, static_cast<char>('a' + (rng() % 6))));
        std::vector<std::string> cur = base;
        const int edits = static_cast<int>(rng() % 8);
        for (int e = 0; e < edits; ++e) {
            const auto pos = cur.empty() ? 0 : rng() % (cur.size() + 1);
            switch (rng() % 3) {
                case 0: cur.insert(cur.begin() + static_cast<long>(pos), std::string(1, static_cast<char>('a' + (rng() % 6)))); break;
                case 1: if (pos < cur.size()) cur.erase(cur.begin() + static_cast<long>(pos)); break;
                default: if (pos < cur.size()) cur[pos] = "Z"; break;
            }
        }
        std::string bs;
        std::string cs;
        for (std::size_t i = 0; i < base.size(); ++i) bs += (i ? "\n" : "") + base[i];
        for (std::size_t i = 0; i < cur.size(); ++i) cs += (i ? "\n" : "") + cur[i];
        const auto changes = diff_lines(bs, cs);
        CHECK(revert_all(bs, cs, changes) == bs);
        std::size_t prev_end = 0;
        for (const LineChange& c : changes) {  // куски по порядку и не слипаются
            CHECK(c.line >= prev_end);
            prev_end = c.line + c.count;
        }
        // Предел правок: один кусок, откат всё равно точный.
        const auto coarse = diff_lines(bs, cs, 1);
        CHECK(revert_all(bs, cs, coarse) == bs);
    }
}
