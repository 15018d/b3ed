// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/editor_view.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace b3ed::ui {

using render::Rect;

float EditorView::gutter_width() const {
    const std::size_t lines = controller_->document().text().line_count();
    const auto digits = static_cast<float>(std::to_string(lines).size());
    return std::round((std::max(digits, 3.0F) + 3) * measurer_->cell_width());
}

void EditorView::set_bounds(const Rect& bounds) {
    bounds_ = bounds;
    const Rect t = text_area();
    controller_->set_viewport(t.w, t.h);
}

Rect EditorView::text_area() const noexcept {
    const float g = gutter_width();
    return {bounds_.x + g, bounds_.y, std::max(0.0F, bounds_.w - g), bounds_.h};
}

bool EditorView::contains(float x, float y) const noexcept {
    return x >= bounds_.x && x < bounds_.right() && y >= bounds_.y && y < bounds_.bottom();
}

std::pair<float, float> EditorView::to_text(float x, float y) const noexcept {
    const Rect t = text_area();
    return {x - t.x, y - t.y};
}

void EditorView::paint_gutter(render::Renderer& r, std::size_t first, std::size_t last) {
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float g = gutter_width();
    const float lh = m.line_height;
    const float baseline_in_line = std::round(((lh - (m.ascent + m.descent)) / 2) + m.ascent);
    r.fill_rect({bounds_.x, bounds_.y, g, bounds_.h}, theme_.gutter_background);

    const TextSnapshot& text = controller_->document().text();
    const std::size_t caret_line = text.line_of_offset(controller_->selections().primary().head);
    std::string number;
    for (std::size_t line = first; line <= last; ++line) {
        const float top = bounds_.y + controller_->line_top(line) - controller_->scroll_y();
        number = std::to_string(line + 1);
        const float x = bounds_.x + g - ((static_cast<float>(number.size()) + 2) * m.cell_width);
        glyphs_->draw_text(font, number, x, top + baseline_in_line,
                           line == caret_line ? theme_.line_number_current : theme_.line_number);
    }
}

void EditorView::paint(render::Renderer& r, bool caret_visible) {
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float lh = m.line_height;
    const float baseline_in_line = std::round(((lh - (m.ascent + m.descent)) / 2) + m.ascent);
    const Rect area = text_area();
    const float sx = controller_->scroll_x();
    const float sy = controller_->scroll_y();
    const TextSnapshot& text = controller_->document().text();
    const SelectionSet& sels = controller_->selections();
    const auto [first, last] = controller_->visible_lines();

    r.push_clip(bounds_);
    r.fill_rect(area, theme_.background);
    paint_gutter(r, first, last);
    r.push_clip(area);

    const float caret_w = std::max(1.0F, std::round(m.cell_width * 0.12F));
    std::string line_text;
    for (std::size_t line = first; line <= last; ++line) {
        const std::size_t ls = text.line_start(line);
        const std::size_t le = text.line_end(line);
        const float top = area.y + controller_->line_top(line) - sy;
        const float x0 = area.x - sx;

        line_text = text.substr(ls, std::min<std::size_t>(le - ls, FontMeasurer::kMaxLayoutBytes + 4));
        const LineLayout& layout = measurer_->layout(line_text);

        // Выделения, задевающие строку: SelectionSet отсортирован — ищем бинарно
        // (на тысячах курсоров перебор всех выделений на каждую строку был бы заметен).
        const auto all = sels.all();
        const auto it = std::ranges::lower_bound(all, ls, std::less<>{}, [](const Selection& s) { return s.end(); });
        const auto on_line = [&](const auto& fn) {
            for (auto s = it; s != all.end() && s->start() <= le; ++s) fn(*s);
        };

        // 1) Подсветка строки с кареткой (под выделениями).
        bool caret_on_line = false;
        on_line([&](const Selection& s) { caret_on_line = caret_on_line || (s.empty() && s.head >= ls && s.head <= le); });
        if (caret_on_line) r.fill_rect({area.x, top, area.w, lh}, theme_.current_line);

        // 2) Выделения.
        on_line([&](const Selection& s) {
            if (s.empty()) return;
            const float a = s.start() <= ls ? 0 : layout.x_of(s.start() - ls);
            // Выделение продолжается за конец строки — показываем захваченный перевод строки.
            const float b = s.end() > le ? layout.width + (m.cell_width * 0.5F) : layout.x_of(s.end() - ls);
            if (b > a) r.fill_rect({x0 + a, top, b - a, lh}, theme_.selection);
        });

        // 3) Текст: только глифы в видимой полосе по горизонтали.
        const float min_x = sx - (m.cell_width * 4);
        const float max_x = sx + area.w;
        for (const LineLayout::Glyph& g : layout.glyphs) {
            if (g.x < min_x) continue;
            if (g.x > max_x) break;
            glyphs_->draw_glyph(measurer_->fonts().font(g.font), g.id, x0 + g.x, top + baseline_in_line, g.y_offset,
                                theme_.text);
        }

        // 4) Каретки.
        if (caret_visible) {
            on_line([&](const Selection& s) {
                if (s.head < ls || s.head > le) return;
                r.fill_rect({std::round(x0 + layout.x_of(s.head - ls)), top, caret_w, lh}, theme_.caret);
            });
        }
    }

    // Композиция IME: поверх текста у основного курсора, с подчёркиванием.
    if (!controller_->preedit().empty()) {
        const auto c = controller_->primary_caret_rect();
        const float x = area.x + c.x;
        const float top = area.y + c.y;
        std::vector<render::ShapedGlyph> shaped;
        font.shape(controller_->preedit(), shaped);
        float w = 0;
        for (const auto& g : shaped) w += g.x_advance;
        r.fill_rect({x, top, w, lh}, theme_.preedit_background);
        glyphs_->draw(font, shaped, x, top + baseline_in_line, theme_.text);
        r.fill_rect({x, top + lh - std::max(1.0F, caret_w), w, std::max(1.0F, caret_w)}, theme_.preedit_underline);
    }

    r.pop_clip();
    r.pop_clip();
}

}  // namespace b3ed::ui
