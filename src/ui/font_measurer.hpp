// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// TextMeasurer на настоящих шрифтах: разбивка строки по шрифтам (основной + запасные),
// шейпинг HarfBuzz, табы, кеш раскладок.

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

#include "render/text/font_set.hpp"
#include "ui/text_layout.hpp"

namespace b3ed::ui {

class FontMeasurer final : public TextMeasurer {
public:
    // Строки длиннее раскладываются только до этого предела (LineLayout::truncated).
    static constexpr std::size_t kMaxLayoutBytes = std::size_t{64} * 1024;

    explicit FontMeasurer(render::FontSet& fonts, int tab_width = 4) noexcept
        : fonts_(&fonts), tab_width_(tab_width) {}

    // Сменить шрифты (масштаб экрана, настройки) — кеш сбрасывается.
    void set_fonts(render::FontSet& fonts);
    void set_tab_width(int tab_width);
    render::FontSet& fonts() const noexcept { return *fonts_; }
    const render::Font& font() const noexcept { return fonts_->primary(); }

    const LineLayout& layout(std::string_view line) override;
    float line_height() const override { return font().metrics().line_height; }
    float cell_width() const override { return font().metrics().cell_width; }
    int tab_width() const override { return tab_width_; }

private:
    void build(std::string_view line, LineLayout& out);
    // Раскладка куска без табов одним шрифтом; pen — позиция пера, base — смещение куска в строке.
    void shape_run(std::string_view line, std::size_t base, std::size_t end, render::FontSet::Index font,
                   float& pen, LineLayout& out);

    render::FontSet* fonts_;
    int tab_width_;
    // Кеш по содержимому строки: правка в одном месте не инвалидирует остальные
    // строки, а одинаковые строки ("}", "") раскладываются один раз.
    std::unordered_map<std::string, LineLayout> cache_;
    std::vector<render::ShapedGlyph> shaped_;
    std::vector<std::uint32_t> cluster_starts_;
    std::string key_;
};

// Символы, которые не начинают новый прогон шрифта, а «прилипают» к предыдущему:
// комбинируемые знаки, вариационные селекторы, ZWJ/ZWNJ. Иначе кластер развалится
// между шрифтами. TODO: полная таблица Unicode (General_Category = Mn/Me/Cf).
bool joins_previous(char32_t cp) noexcept;

}  // namespace b3ed::ui
