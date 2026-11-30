// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "render/text/font.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "render/text/font_locator.hpp"

using namespace b3ed::render;

namespace {

// Шрифт из системы. В голых CI-контейнерах шрифтов может не быть — тогда тест
// явно пропускается (MESSAGE), а не падает.
std::optional<Font> system_mono(float size) {
    const auto file = find_font("monospace");
    if (!file) return std::nullopt;
    auto font = Font::load(file->path, file->face_index, size);
    if (!font) return std::nullopt;
    return std::move(*font);
}

}  // namespace

TEST_CASE("font: metrics, shaping and rasterization") {
    auto font = system_mono(16.0F);
    if (!font) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    const FontMetrics& m = font->metrics();
    CHECK(m.ascent > 8);
    CHECK(m.descent > 1);
    CHECK(m.line_height >= m.ascent + m.descent);
    CHECK(m.cell_width > 5);

    std::vector<ShapedGlyph> g;
    font->shape("abc", g);
    REQUIRE(g.size() == 3);
    for (const ShapedGlyph& s : g) {
        CHECK(s.glyph != 0);
        CHECK(s.x_advance == doctest::Approx(m.cell_width));  // моноширинный
    }
    CHECK(g[1].cluster == 1);

    // Кластеры — байтовые смещения UTF-8.
    font->shape("Яa", g);
    REQUIRE(g.size() == 2);
    CHECK(g[1].cluster == 2);

    font->shape("", g);
    CHECK(g.empty());

    font->shape("x", g);
    const GlyphBitmap b0 = font->rasterize(g[0].glyph, 0);
    CHECK(b0.width > 0);
    CHECK(b0.height > 0);
    CHECK(b0.pixels.size() == static_cast<std::size_t>(b0.width * b0.height));
    for (int bin = 1; bin < Font::kSubpixelBins; ++bin) {
        const GlyphBitmap b = font->rasterize(g[0].glyph, bin);
        CHECK(b.height == b0.height);
        CHECK(b.pixels != b0.pixels);  // сдвиг на долю пикселя меняет растр
    }

    font->shape(" ", g);
    CHECK(font->rasterize(g[0].glyph, 0).width == 0);  // пробел без растра
}

TEST_CASE("font: errors") {
    CHECK_FALSE(Font::load("/nonexistent/font.ttf", 0, 12));
    CHECK_FALSE(Font::load(__FILE__, 0, 12));  // не шрифт
}

TEST_CASE("font catalog: sorted unique families can be resolved") {
    const auto families = list_font_families();
    REQUIRE(families);
    CHECK(std::ranges::is_sorted(*families));
    CHECK(std::ranges::adjacent_find(*families) == families->end());
    if (system_mono(16)) CHECK_FALSE(families->empty());
    for (const auto& family : *families) {
        CHECK_FALSE(family.empty());
        CHECK(find_font(family).has_value());
    }
}
