// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/font_measurer.hpp"

#include <algorithm>
#include <cmath>

#include "core/utf8.hpp"

namespace b3ed::ui {
namespace {

// Предел кеша: при переполнении он очищается целиком (видимые строки
// перераскладываются за кадр — проще и дешевле поддержки LRU).
constexpr std::size_t kMaxCachedLines = 16384;

}  // namespace

bool joins_previous(char32_t cp) noexcept {
    return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) || (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xFE20 && cp <= 0xFE2F) ||
           cp == 0x200C || cp == 0x200D || (cp >= 0x1F3FB && cp <= 0x1F3FF) || (cp >= 0xE0100 && cp <= 0xE01EF);
}

void FontMeasurer::set_fonts(render::FontSet& fonts) {
    fonts_ = &fonts;
    cache_.clear();
}

void FontMeasurer::set_tab_width(int tab_width) { tab_width_ = tab_width; }  // кеш различает ширину таба

const LineLayout& FontMeasurer::layout(std::string_view line, int tab_width) {
    // Ширина таба — в ключе, только если в строке есть таб: ключ такой строки начинается
    // с '\t', а строка без табов так начинаться не может — ключи не пересекаются.
    key_.clear();
    if (line.find('\t') != std::string_view::npos) {
        key_.push_back('\t');
        key_.push_back(static_cast<char>(tab_width));
    }
    key_.append(line);
    if (const auto it = cache_.find(key_); it != cache_.end()) return it->second;
    if (cache_.size() >= kMaxCachedLines) cache_.clear();
    LineLayout l;
    build(line, tab_width, l);
    return cache_.emplace(key_, std::move(l)).first->second;
}

void FontMeasurer::shape_run(std::string_view line, std::size_t base, std::size_t end,
                             render::FontSet::Index font_index, float& pen, LineLayout& out) {
    const std::string_view seg = line.substr(base, end - base);
    const render::Font& font = fonts_->font(font_index);
    bool rtl = false;
    font.shape(seg, shaped_, &rtl);
    out.has_rtl = out.has_rtl || rtl;

    // Начала кластеров по возрастанию — чтобы найти конец каждого кластера при любом
    // направлении (в RTL-прогоне глифы идут с убывающими кластерами).
    cluster_starts_.clear();
    for (const auto& g : shaped_) cluster_starts_.push_back(g.cluster);
    std::ranges::sort(cluster_starts_);
    const auto [dup_begin, dup_end] = std::ranges::unique(cluster_starts_);
    cluster_starts_.erase(dup_begin, dup_end);

    std::size_t g = 0;
    while (g < shaped_.size()) {
        const std::uint32_t cluster = shaped_[g].cluster;
        const float cluster_x = pen;
        std::size_t h = g;
        while (h < shaped_.size() && shaped_[h].cluster == cluster) {
            out.glyphs.push_back({shaped_[h].glyph, pen + shaped_[h].x_offset, shaped_[h].y_offset, font_index,
                                  static_cast<std::uint32_t>(base + cluster)});
            pen += shaped_[h].x_advance;
            ++h;
        }
        const auto next = std::ranges::upper_bound(cluster_starts_, cluster);
        const std::size_t cluster_end = next != cluster_starts_.end() ? *next : seg.size();
        // Каретки внутри кластера — равномерно по кодовым точкам (лигатуры "->", "!=");
        // в RTL первая кодовая точка кластера — у правого края.
        std::size_t points = 0;
        for (std::size_t i = cluster; i < cluster_end; i += utf8::decode(seg, i).len) ++points;
        std::size_t k = 0;
        for (std::size_t i = cluster; i < cluster_end; i += utf8::decode(seg, i).len, ++k) {
            float t = points > 0 ? static_cast<float>(k) / static_cast<float>(points) : 0;
            if (rtl) t = 1.0F - t;
            out.carets.push_back({static_cast<std::uint32_t>(base + i), cluster_x + ((pen - cluster_x) * t)});
        }
        g = h;
    }
}

void FontMeasurer::build(std::string_view line, int tab_width, LineLayout& out) {
    out.truncated = line.size() > kMaxLayoutBytes;
    if (out.truncated) {
        std::size_t cut = kMaxLayoutBytes;  // не режем посреди UTF-8 символа
        while (cut > 0 && utf8::is_continuation(static_cast<unsigned char>(line[cut]))) --cut;
        line = line.substr(0, cut);
    }
    const float cell = font().metrics().cell_width;
    float pen = 0;
    std::size_t run_start = 0;
    render::FontSet::Index run_font = 0;
    for (std::size_t i = 0; i < line.size();) {
        const utf8::Decoded d = utf8::decode(line, i);
        if (d.cp == U'\t') {
            if (i > run_start) shape_run(line, run_start, i, run_font, pen, out);
            out.carets.push_back({static_cast<std::uint32_t>(i), pen});
            pen = next_tab_stop(pen, cell, tab_width);
            i += d.len;
            run_start = i;
            run_font = 0;
            continue;
        }
        // Смена шрифта начинает новый прогон (знаки и ZWJ остаются с базовым символом).
        if (!joins_previous(d.cp)) {
            const render::FontSet::Index f = fonts_->font_for(d.cp);
            if (f != run_font && i > run_start) {
                shape_run(line, run_start, i, run_font, pen, out);
                run_start = i;
            }
            run_font = f;
        }
        i += d.len;
    }
    if (line.size() > run_start) shape_run(line, run_start, line.size(), run_font, pen, out);
    out.carets.push_back({static_cast<std::uint32_t>(line.size()), pen});
    out.width = pen;
    // Инвариант LineLayout: каретки отсортированы по byte (RTL-прогоны дают их вразнобой).
    if (out.has_rtl) std::ranges::stable_sort(out.carets, {}, &LineLayout::Caret::byte);
}

}  // namespace b3ed::ui
