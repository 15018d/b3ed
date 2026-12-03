// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <algorithm>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "core/utf8.hpp"
#include "core/grapheme.hpp"
#include "render/text/font_set.hpp"
#include "ui/font_measurer.hpp"

using namespace b3ed;
using namespace b3ed::ui;

namespace {

std::optional<render::FontSet> system_fonts() {
    auto fonts = render::FontSet::load("monospace", 16.0F);
    if (!fonts) return std::nullopt;
    return std::move(*fonts);
}

// Инварианты LineLayout: каретки по возрастанию byte, ровно по одной на каждой
// границе графемы, первая — 0, последняя — длина строки.
void check_invariants(const LineLayout& l, std::string_view line) {
    std::vector<std::uint32_t> expected;
    grapheme::State state;
    for (std::size_t i = 0; i < line.size();) {
        const auto cp = utf8::decode(line, i);
        if (state.boundary_before(cp.cp, cp.cp == utf8::kReplacement && cp.len == 1)) expected.push_back(static_cast<std::uint32_t>(i));
        i += cp.len;
    }
    expected.push_back(static_cast<std::uint32_t>(line.size()));
    std::vector<std::uint32_t> got;
    for (const auto& c : l.carets) got.push_back(c.byte);
    REQUIRE(got == expected);
    for (const auto& c : l.carets) {
        REQUIRE(c.x >= 0);
        REQUIRE(c.x <= l.width + 0.01F);
    }
}

}  // namespace

TEST_CASE("font_measurer: invariants on random mixed-script lines") {
    auto fonts = system_fonts();
    if (!fonts) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    FontMeasurer m(*fonts);
    std::mt19937 rng(5);
    const std::string alphabet[] = {"a", "Z", " ", "\t", "->", "!=", "ж", "Ё", "e\xCC\x81", "\xD7\xA9",
                                    "\xD7\x9C", "\xE6\xBC\xA2", "\xEF\x82\x9B", "\xF0\x9F\x98\x80", "1"};
    for (int round = 0; round < 300; ++round) {
        std::string line;
        const int n = static_cast<int>(rng() % 20);
        for (int i = 0; i < n; ++i) line += alphabet[rng() % std::size(alphabet)];
        const LineLayout& l = m.layout(line);
        CAPTURE(line);
        check_invariants(l, line);
        if (!l.has_rtl) {
            // Для письма слева направо x монотонен, а hit — обратная к x_of.
            for (std::size_t i = 1; i < l.carets.size(); ++i) REQUIRE(l.carets[i].x >= l.carets[i - 1].x);
            for (const auto& c : l.carets) {
                const bool zero_width = std::ranges::count_if(l.carets, [&](const auto& o) { return o.x == c.x; }) > 1;
                if (!zero_width) REQUIRE(l.hit(c.x) == c.byte);
            }
        }
    }
}

TEST_CASE("font_measurer: monospace cells, tabs, fallback and RTL") {
    auto fonts = system_fonts();
    if (!fonts) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    FontMeasurer m(*fonts, 4);
    const float cell = m.cell_width();

    const LineLayout& ascii = m.layout("abcd");
    CHECK(ascii.width == doctest::Approx(4 * cell));
    CHECK(ascii.x_of(2) == doctest::Approx(2 * cell));

    const LineLayout& tab = m.layout("a\tb");
    CHECK(tab.x_of(2) == doctest::Approx(4 * cell));  // таб до колонки 4

    const LineLayout& comb = m.layout("e\xCC\x81x");  // e + комбинируемое ударение
    CHECK(comb.x_of(3) == doctest::Approx(cell));     // знак не занимает ячейку

    // Иврит: если в системе есть шрифт с ним, глифы берутся из запасного шрифта,
    // строка помечается как RTL, а инварианты кареток соблюдены.
    const std::string hebrew = "ab \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";  // "ab שלום"
    const LineLayout& h = m.layout(hebrew);
    check_invariants(h, hebrew);
    if (fonts->font_for(U'ש') != 0) {
        CHECK(h.has_rtl);
        CHECK(std::ranges::any_of(h.glyphs, [](const auto& g) { return g.font != 0; }));
    } else {
        MESSAGE("no font with Hebrew installed — fallback part skipped");
    }

    // Символ, которого нет ни в одном шрифте, кешируется как «основной шрифт».
    CHECK(fonts->font_for(0x10FFFD) == 0);
    CHECK(fonts->font_for(0x10FFFD) == 0);
}

TEST_CASE("font_measurer: tab width per view, one shared cache") {
    auto fonts = system_fonts();
    if (!fonts) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    FontMeasurer base(*fonts, 4);
    const float cell = base.cell_width();
    ViewMeasurer two(base, 2);
    ViewMeasurer eight(base, 8);
    // Одна и та же строка с табом — разная ширина в разных видах (кеш не путает их).
    CHECK(two.layout("\tx").x_of(1) == doctest::Approx(2 * cell));
    CHECK(eight.layout("\tx").x_of(1) == doctest::Approx(8 * cell));
    CHECK(two.layout("\tx").x_of(1) == doctest::Approx(2 * cell));
    CHECK(base.layout("\tx").x_of(1) == doctest::Approx(4 * cell));
    CHECK(eight.layout("ab").width == doctest::Approx(2 * cell));
    eight.set_tab_width(3);
    CHECK(eight.tab_width() == 3);
    CHECK(eight.layout("\tx").x_of(1) == doctest::Approx(3 * cell));
}

TEST_CASE("font_measurer graphemes: combining, emoji and Indic clusters have no inner carets") {
    auto fonts = system_fonts(); if (!fonts) { MESSAGE("no monospace font installed — skipping"); return; }
    FontMeasurer m(*fonts);
    for (const std::string cluster : {"é", "👩🏽‍💻", "🇷🇺", "각", "क्ष", "1️⃣"}) {
        const auto& layout = m.layout(cluster); REQUIRE(layout.carets.size() == 2);
        CHECK(layout.carets[0].byte == 0); CHECK(layout.carets[1].byte == cluster.size());
        for (float x = 0; x <= layout.width; x += 1) {
            const auto hit = layout.hit(x); CHECK((hit == 0 || hit == cluster.size()));
        }
    }
    check_invariants(m.layout("fi f́i != ->"), "fi f́i != ->");
}
TEST_CASE("font_measurer graphemes: layout truncation ends before a complete cluster") {
    auto fonts = system_fonts(); if (!fonts) { MESSAGE("no monospace font installed — skipping"); return; }
    FontMeasurer m(*fonts);
    const std::string text = std::string(FontMeasurer::kMaxLayoutBytes - 1, 'x') + "éZ";
    const auto& layout = m.layout(text); CHECK(layout.truncated);
    REQUIRE_FALSE(layout.carets.empty()); CHECK(layout.carets.back().byte == FontMeasurer::kMaxLayoutBytes - 1);
    std::string oversized = "e"; for (int i = 0; i < 40000; ++i) oversized += "́";
    const auto& clipped = m.layout(oversized); CHECK(clipped.truncated); REQUIRE(clipped.carets.size() == 1);
    CHECK(clipped.carets.back().byte == 0);
}

TEST_CASE("font_measurer: long unique lines stay within the cache byte budget") {
    auto fonts = system_fonts();
    if (!fonts) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    FontMeasurer m(*fonts);
    std::string line(FontMeasurer::kMaxLayoutBytes, 'a');
    for (int i = 0; i < 32; ++i) {
        line[0] = static_cast<char>('A' + i);
        const auto& layout = m.layout(line);
        REQUIRE_FALSE(layout.glyphs.empty());
        CHECK(layout.carets.back().byte == line.size());
        CHECK(m.cached_bytes() <= FontMeasurer::kMaxCacheBytes);
    }
    CHECK(m.cached_bytes() > 0);
    const auto& truncated = m.layout(line + "extra");
    CHECK(truncated.truncated);
    const auto bytes = m.cached_bytes();
    (void)m.layout(line + "another suffix");
    CHECK(m.cached_bytes() == bytes);  // одинаковый усечённый префикс использует одну запись
    const auto& combined = m.layout(line + "\xCC\x81" + "tail");
    CHECK(combined.carets.back().byte == line.size() - 1);  // графема пересекла предел
    CHECK(m.cached_bytes() <= FontMeasurer::kMaxCacheBytes);
    m.set_fonts(*fonts);
    CHECK(m.cached_bytes() == 0);
}
