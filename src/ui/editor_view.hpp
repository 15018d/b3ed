// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Отрисовка виджета редактора: гуттер с номерами строк, подсветка текущей строки,
// выделения, текст, каретки, композиция IME. Состояние берёт у EditorController
// и ничего в нём не меняет, кроме размера области просмотра.

#include <cstdint>
#include <string_view>
#include <vector>

#include "core/line_diff.hpp"

#include "core/text_style.hpp"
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
    EditorView(EditorController& controller, ViewMeasurer& measurer, render::GlyphCache& glyphs,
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
    // Раскраска (подсветка синтаксиса); nullptr — одним цветом. Владелец — снаружи.
    void set_styler(TextStyler* styler) noexcept { styler_ = styler; }
    TextStyler* styler() const noexcept { return styler_; }
    const EditorTheme& theme() const noexcept { return theme_; }
    // Изменённые строки (относительно git) — полоски в гаттере; по возрастанию строк.
    void set_line_changes(std::vector<LineChange> changes);
    const std::vector<LineChange>& line_changes() const noexcept { return changes_; }
    std::uint64_t revision() const noexcept { return revision_; }

    void paint(render::Renderer& r, bool caret_visible);

private:
    float gutter_width() const;
    void paint_gutter(render::Renderer& r, std::size_t first, std::size_t last);
    void paint_line_changes(render::Renderer& r, std::size_t first, std::size_t last);

    // Визуальный ряд строки на экране: байты строки [ls, le), ряда — [ls+rs, ls+re).
    struct Row {
        std::size_t ls = 0;
        std::size_t le = 0;
        std::size_t rs = 0;
        std::size_t re = 0;
        bool last = false;
        float top = 0;
        float shift = 0;  // x раскладки строки → x на экране
        float height = 0;
    };
    // Подсветка диапазонов (совпадения поиска) в ряду — под выделениями.
    void paint_highlights(render::Renderer& r, const LineLayout& layout, const Row& row);
    void paint_decorations(render::Renderer& r, const LineLayout& layout, const Row& row,
                           DecorationStyle style, float underline_y = 0);
    // Волнистые подчёркивания (диагностика) — поверх текста, под базовой линией.
    void paint_underlines(render::Renderer& r, const LineLayout& layout, const Row& row, float y_in_line);
    // Глифы ряда в пределах [min_x, max_x) раскладки — цветом раскраски (подсветка синтаксиса).
    void paint_glyphs(const LineLayout& layout, const Row& row, float min_x, float max_x, float baseline);
    // Метки рисуются по готовым позициям каретки, без изменения шейпинга и ширины табов.
    void paint_whitespace(render::Renderer& r, std::string_view line, const LineLayout& layout,
                          const Row& row, float min_x, float max_x);

    EditorController* controller_;
    ViewMeasurer* measurer_;
    render::GlyphCache* glyphs_;
    EditorViewOptions options_;
    EditorTheme theme_;
    TextStyler* styler_ = nullptr;
    std::vector<StyleSpan> spans_;  // раскраска видимого диапазона (переиспользуется)
    std::vector<LineChange> changes_;
    std::uint64_t revision_ = 0;  // растёт при смене отметок — перерисовать
    render::Rect bounds_;
};

}  // namespace b3ed::ui
