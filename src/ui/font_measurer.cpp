// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/font_measurer.hpp"

#include <algorithm>

#include "core/utf8.hpp"

namespace b3ed::ui {
namespace {

// Предел кеша: при переполнении он очищается целиком (видимые строки
// перераскладываются за кадр — проще и дешевле поддержки LRU).
constexpr std::size_t kMaxCachedLines = 16384;

}  // namespace

void FontMeasurer::set_font(const render::Font& font) {
    font_ = &font;
    cache_.clear();
}

void FontMeasurer::set_tab_width(int tab_width) {
    if (tab_width == tab_width_) return;
    tab_width_ = tab_width;
    cache_.clear();
}

const LineLayout& FontMeasurer::layout(std::string_view line) {
    key_.assign(line);
    if (const auto it = cache_.find(key_); it != cache_.end()) return it->second;
    if (cache_.size() >= kMaxCachedLines) cache_.clear();
    LineLayout l;
    build(line, l);
    return cache_.emplace(key_, std::move(l)).first->second;
}

void FontMeasurer::build(std::string_view line, LineLayout& out) {
    out.truncated = line.size() > kMaxLayoutBytes;
    if (out.truncated) {
        std::size_t cut = kMaxLayoutBytes;  // не режем посреди UTF-8 символа
        while (cut > 0 && utf8::is_continuation(static_cast<unsigned char>(line[cut]))) --cut;
        line = line.substr(0, cut);
    }
    const float cell = font_->metrics().cell_width;
    float pen = 0;
    std::size_t base = 0;  // байтовое смещение текущего сегмента (между табами)
    while (base <= line.size()) {
        const std::size_t tab = line.find('\t', base);
        const std::string_view seg = line.substr(base, tab == std::string_view::npos ? std::string_view::npos : tab - base);
        if (!seg.empty()) {
            font_->shape(seg, shaped_);
            // Позиции кластеров: x начала каждого кластера.
            std::size_t g = 0;
            while (g < shaped_.size()) {
                const std::uint32_t cluster = shaped_[g].cluster;
                const float cluster_x = pen;
                std::size_t h = g;
                while (h < shaped_.size() && shaped_[h].cluster == cluster) {
                    out.glyphs.push_back({shaped_[h].glyph, pen + shaped_[h].x_offset, shaped_[h].y_offset});
                    pen += shaped_[h].x_advance;
                    ++h;
                }
                const std::size_t cluster_end = h < shaped_.size() ? shaped_[h].cluster : seg.size();
                // Каретки внутри кластера — равномерно по кодовым точкам (лигатуры).
                std::size_t points = 0;
                for (std::size_t i = cluster; i < cluster_end; i += utf8::decode(seg, i).len) ++points;
                std::size_t k = 0;
                for (std::size_t i = cluster; i < cluster_end; i += utf8::decode(seg, i).len, ++k) {
                    const float t = points > 0 ? static_cast<float>(k) / static_cast<float>(points) : 0;
                    out.carets.push_back({static_cast<std::uint32_t>(base + i), cluster_x + ((pen - cluster_x) * t)});
                }
                g = h;
            }
        }
        if (tab == std::string_view::npos) break;
        out.carets.push_back({static_cast<std::uint32_t>(tab), pen});
        pen = next_tab_stop(pen, cell, tab_width_);
        base = tab + 1;
    }
    out.carets.push_back({static_cast<std::uint32_t>(line.size()), pen});
    out.width = pen;
}

}  // namespace b3ed::ui
