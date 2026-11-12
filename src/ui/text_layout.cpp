// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/text_layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "core/utf8.hpp"
#include "core/grapheme.hpp"

namespace b3ed::ui {

float LineLayout::x_of(std::size_t byte) const noexcept {
    if (carets.empty()) return 0;
    // Последняя каретка с byte <= запрошенного.
    const auto it = std::ranges::upper_bound(carets, byte, std::less<>{}, [](const Caret& c) { return std::size_t{c.byte}; });
    if (it == carets.begin()) return carets.front().x;
    return std::prev(it)->x;
}

std::size_t LineLayout::hit(float x) const noexcept {
    if (carets.empty()) return 0;
    if (has_rtl) {  // x не монотонен — ближайшая каретка линейным поиском
        const auto best = std::ranges::min_element(carets, {}, [x](const Caret& c) { return std::abs(c.x - x); });
        return best->byte;
    }
    const auto it = std::ranges::lower_bound(carets, x, std::less<>{}, &Caret::x);
    if (it == carets.begin()) return carets.front().byte;
    if (it == carets.end()) return carets.back().byte;
    const Caret& right = *it;
    const Caret& left = *std::prev(it);
    return x - left.x <= right.x - x ? left.byte : right.byte;
}

float next_tab_stop(float x, float cell_width, int tab_width) noexcept {
    const float tab = cell_width * static_cast<float>(tab_width);
    if (tab <= 0) return x;
    return (std::floor((x / tab) + (0.5F / static_cast<float>(tab_width))) + 1) * tab;
}

const LineLayout& CellMeasurer::layout(std::string_view line) {
    LineLayout& l = scratch_;
    l.carets.clear();
    l.glyphs.clear();
    l.truncated = false;
    float x = 0;
    float cluster_x = 0;
    grapheme::State state;
    for (std::size_t i = 0; i < line.size();) {
        const utf8::Decoded d = utf8::decode(line, i);
        const bool boundary = state.boundary_before(d.cp, d.cp == utf8::kReplacement && d.len == 1);
        if (boundary) { l.carets.push_back({static_cast<std::uint32_t>(i), x}); cluster_x = x; }
        if (d.cp == U'\t') {
            x = next_tab_stop(x, cell_, tab_width_);
        } else {
            l.glyphs.push_back({d.cp, cluster_x, 0, 0, static_cast<std::uint32_t>(i)});
            if (boundary) x += cell_;
        }
        i += d.len;
    }
    l.carets.push_back({static_cast<std::uint32_t>(line.size()), x});
    l.width = x;
    return l;
}

}  // namespace b3ed::ui
