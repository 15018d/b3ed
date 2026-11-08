// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Отрисовка виджета редактора: гуттер с номерами строк, подсветка текущей строки,
// выделения, текст, каретки, композиция IME. Состояние берёт у EditorController
// и ничего в нём не меняет, кроме размера области просмотра.

#include "render/renderer.hpp"
#include "render/text/glyph_cache.hpp"
#include "ui/editor_controller.hpp"
#include "ui/font_measurer.hpp"
#include "ui/theme.hpp"

namespace b3ed::ui {

struct EditorViewOptions {
    bool gutter = true;                  // номера строк
    bool highlight_current_line = true;
};

class EditorView {
public:
    EditorView(EditorController& controller, FontMeasurer& measurer, render::GlyphCache& glyphs,
               EditorViewOptions options = {}) noexcept
        : controller_(&controller), measurer_(&measurer), glyphs_(&glyphs), options_(options) {}

    // Прямоугольник всего виджета (гуттер + текст), пиксели окна.
    void set_bounds(const render::Rect& bounds);
    const render::Rect& bounds() const noexcept { return bounds_; }
    // Область текста (без гуттера).
    render::Rect text_area() const noexcept;
    bool contains(float x, float y) const noexcept;
    // Точка окна → координаты области текста (для мыши в контроллер).
    std::pair<float, float> to_text(float x, float y) const noexcept;

    void set_theme(const EditorTheme& theme) { theme_ = theme; }
    const EditorTheme& theme() const noexcept { return theme_; }

    void paint(render::Renderer& r, bool caret_visible);

private:
    float gutter_width() const;
    void paint_gutter(render::Renderer& r, std::size_t first, std::size_t last);

    EditorController* controller_;
    FontMeasurer* measurer_;
    render::GlyphCache* glyphs_;
    EditorViewOptions options_;
    EditorTheme theme_;
    render::Rect bounds_;
};

}  // namespace b3ed::ui
