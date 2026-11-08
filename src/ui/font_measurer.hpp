// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// TextMeasurer на настоящем шрифте: шейпинг HarfBuzz, табы, кеш раскладок.

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

#include "render/text/font.hpp"
#include "ui/text_layout.hpp"

namespace b3ed::ui {

class FontMeasurer final : public TextMeasurer {
public:
    // Строки длиннее раскладываются только до этого предела (LineLayout::truncated).
    static constexpr std::size_t kMaxLayoutBytes = std::size_t{64} * 1024;

    explicit FontMeasurer(const render::Font& font, int tab_width = 4) noexcept
        : font_(&font), tab_width_(tab_width) {}

    // Сменить шрифт (масштаб экрана, настройки) — кеш сбрасывается.
    void set_font(const render::Font& font);
    void set_tab_width(int tab_width);
    const render::Font& font() const noexcept { return *font_; }

    const LineLayout& layout(std::string_view line) override;
    float line_height() const override { return font_->metrics().line_height; }
    float cell_width() const override { return font_->metrics().cell_width; }

private:
    void build(std::string_view line, LineLayout& out);

    const render::Font* font_;
    int tab_width_;
    // Кеш по содержимому строки: правка в одном месте не инвалидирует остальные
    // строки, а одинаковые строки ("}", "") раскладываются один раз.
    std::unordered_map<std::string, LineLayout> cache_;
    std::vector<render::ShapedGlyph> shaped_;
    std::string key_;
};

}  // namespace b3ed::ui
