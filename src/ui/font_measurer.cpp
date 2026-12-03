// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/font_measurer.hpp"

#include <algorithm>
#include <cmath>

#include "core/utf8.hpp"
#include "core/grapheme.hpp"

namespace b3ed::ui {
namespace {

// Предел кеша: при переполнении он очищается целиком (видимые строки
// перераскладываются за кадр — проще и дешевле поддержки LRU).
constexpr std::size_t kMaxCachedLines = 16384;

}  // namespace

void FontMeasurer::set_fonts(render::FontSet& fonts) {
    ++revision_;
    fonts_ = &fonts;
    cache_.clear();
    cached_bytes_ = 0;
}

void FontMeasurer::set_tab_width(int tab_width) { if (tab_width_ != tab_width) ++revision_; tab_width_ = tab_width; }  // кеш различает ширину таба

void FontMeasurer::set_key(std::string_view line, int tab_width) {
    const bool truncated = line.size() > kMaxLayoutBytes;
    if (truncated) line = line.substr(0, grapheme::floor(line, kMaxLayoutBytes));
    // В ключе только реально раскладываемый префикс; флаг отличает усечённую строку
    // от полной. Граница графемы зависит и от первого символа за пределом префикса.
    key_.clear();
    key_.push_back(truncated ? '1' : '0');
    key_.push_back(line.find('\t') == std::string_view::npos ? '\0' : static_cast<char>(tab_width));
    key_.append(line);
}

const LineLayout& FontMeasurer::layout(std::string_view line, int tab_width) {
    set_key(line, tab_width);
    if (const auto it = cache_.find(key_); it != cache_.end()) return it->second;
    LineLayout l;
    build(line, tab_width, l);
    // Учитываем выделенные ёмкости, а не только число строк: длинная строка содержит
    // десятки тысяч кареток и глифов. Ключ копируется с собственной ёмкостью.
    std::string key(key_);
    const auto bytes = sizeof(std::pair<const std::string, LineLayout>) + key.capacity() + 1 +
        (l.carets.capacity() * sizeof(LineLayout::Caret)) + (l.glyphs.capacity() * sizeof(LineLayout::Glyph));
    if (bytes > kMaxCacheBytes) {
        uncached_layout_ = std::move(l);
        return uncached_layout_;
    }
    if (cache_.size() >= kMaxCachedLines || bytes > kMaxCacheBytes - cached_bytes_) {
        cache_.clear();
        cached_bytes_ = 0;
    }
    cached_bytes_ += bytes;
    return cache_.emplace(std::move(key), std::move(l)).first->second;
}

void FontMeasurer::draw_text(render::GlyphCache& glyphs, std::string_view text, float x,
                             float baseline, render::Color color) {
    // layout() может очистить полный кеш. Во время рисования это недопустимо:
    // например, подсветка совпадений ещё использует раскладку полной строки.
    set_key(text, tab_width_);
    const auto cached = cache_.find(key_);
    const LineLayout* shaped = nullptr;
    if (cached != cache_.end()) {
        shaped = &cached->second;
    } else {
        paint_layout_.carets.clear();
        paint_layout_.glyphs.clear();
        paint_layout_.has_rtl = false;
        build(text, tab_width_, paint_layout_);
        shaped = &paint_layout_;
    }
    for (const auto& glyph : shaped->glyphs)
        glyphs.draw_glyph(fonts_->font(glyph.font), glyph.id, x + glyph.x, baseline,
                          glyph.y_offset, color);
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
        // Лигатура может объединять несколько графем; делим ширину между ними.
        // Границы шейпинга внутри одной графемы кареток не создают.
        const auto first = std::ranges::lower_bound(grapheme_starts_, base + cluster);
        const auto last = std::ranges::lower_bound(grapheme_starts_, base + cluster_end);
        const auto points = static_cast<std::size_t>(last - first);
        std::size_t k = 0;
        for (auto caret = first; caret != last; ++caret, ++k) {
            float t = static_cast<float>(k) / static_cast<float>(points);
            if (rtl) t = 1.0F - t;
            out.carets.push_back({*caret, cluster_x + ((pen - cluster_x) * t)});
        }
        g = h;
    }
}

void FontMeasurer::build(std::string_view line, int tab_width, LineLayout& out) {
    out.truncated = line.size() > kMaxLayoutBytes;
    if (out.truncated) {
        line = line.substr(0, grapheme::floor(line, kMaxLayoutBytes));
    }
    const float cell = font().metrics().cell_width;
    float pen = 0;
    grapheme_starts_.clear();
    grapheme::State state;
    for (std::size_t i = 0; i < line.size();) {
        const auto cp = utf8::decode(line, i);
        if (state.boundary_before(cp.cp, cp.cp == utf8::kReplacement && cp.len == 1))
            grapheme_starts_.push_back(static_cast<std::uint32_t>(i));
        i += cp.len;
    }
    grapheme_starts_.push_back(static_cast<std::uint32_t>(line.size()));
    std::size_t boundary_index = 0;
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
        // Прогон шрифта не разрезает графему, включая всю ZWJ-последовательность.
        while (grapheme_starts_[boundary_index] < i) ++boundary_index;
        if (grapheme_starts_[boundary_index] == i) {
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
