// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// TextMeasurer на настоящих шрифтах: разбивка строки по шрифтам (основной + запасные),
// шейпинг HarfBuzz, табы, кеш раскладок.
//
// Ширина таба — своя у каждого вида (tab_size для языка, отступ, найденный в файле):
// ViewMeasurer — лёгкий адаптер вида над общим FontMeasurer (кеш раскладок — один).

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

#include "render/text/font_set.hpp"
#include "render/text/glyph_cache.hpp"
#include "ui/text_layout.hpp"

namespace b3ed::ui {

class FontMeasurer final : public TextMeasurer {
public:
    // Строки длиннее раскладываются только до этого предела (LineLayout::truncated).
    static constexpr std::size_t kMaxLayoutBytes = std::size_t{64} * 1024;

    static constexpr std::size_t kMaxCacheBytes = std::size_t{16} << 20U;
    explicit FontMeasurer(render::FontSet& fonts, int tab_width = 4) noexcept
        : fonts_(&fonts), tab_width_(tab_width) {}
    std::size_t cached_bytes() const noexcept { return cached_bytes_; }

    // Сменить шрифты (масштаб экрана, настройки) — кеш сбрасывается.
    void set_fonts(render::FontSet& fonts);
    void set_tab_width(int tab_width) override;
    render::FontSet& fonts() const noexcept { return *fonts_; }
    const render::Font& font() const noexcept { return fonts_->primary(); }

    const LineLayout& layout(std::string_view line) override { return layout(line, tab_width_); }
    // Раскладка с заданной шириной таба (строки без табов кешируются одинаково для всех).
    const LineLayout& layout(std::string_view line, int tab_width);
    // Надписи интерфейса используют те же глифы и запасные шрифты, что измерение.
    // Отрисовка не вытесняет кеш: вызывающий код может держать ссылку на раскладку.
    void draw_text(render::GlyphCache& glyphs, std::string_view text, float x, float baseline,
                   render::Color color);
    std::uint64_t revision() const noexcept { return revision_; }
    float line_height() const override { return font().metrics().line_height; }
    float cell_width() const override { return font().metrics().cell_width; }
    int tab_width() const override { return tab_width_; }

private:
    void set_key(std::string_view line, int tab_width);
    void build(std::string_view line, int tab_width, LineLayout& out);
    // Раскладка куска без табов одним шрифтом; pen — позиция пера, base — смещение куска в строке.
    void shape_run(std::string_view line, std::size_t base, std::size_t end, render::FontSet::Index font,
                   float& pen, LineLayout& out);

    render::FontSet* fonts_;
    int tab_width_;
    std::uint64_t revision_ = 1;
    // Кеш по содержимому строки: правка в одном месте не инвалидирует остальные
    // строки, а одинаковые строки ("}", "") раскладываются один раз.
    std::unordered_map<std::string, LineLayout> cache_;
    std::size_t cached_bytes_ = 0;
    LineLayout uncached_layout_;  // отдельна от paint_layout_: draw_text не портит ссылку
    std::vector<render::ShapedGlyph> shaped_;
    std::vector<std::uint32_t> cluster_starts_;
    std::vector<std::uint32_t> grapheme_starts_;
    LineLayout paint_layout_;
    std::string key_;
};

// Измеритель вида: шрифты и кеш — общего FontMeasurer, ширина таба — своя.
class ViewMeasurer final : public TextMeasurer {
public:
    ViewMeasurer(FontMeasurer& base, int tab_width) noexcept : base_(&base), tab_width_(tab_width) {}

    FontMeasurer& base() const noexcept { return *base_; }
    render::FontSet& fonts() const noexcept { return base_->fonts(); }
    const render::Font& font() const noexcept { return base_->font(); }

    const LineLayout& layout(std::string_view line) override { return base_->layout(line, tab_width_); }
    float line_height() const override { return base_->line_height(); }
    float cell_width() const override { return base_->cell_width(); }
    int tab_width() const override { return tab_width_; }
    void set_tab_width(int tab_width) override { tab_width_ = tab_width; }

private:
    FontMeasurer* base_;
    int tab_width_;
};

}  // namespace b3ed::ui
