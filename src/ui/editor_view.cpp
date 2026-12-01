// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/editor_view.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <string>

namespace b3ed::ui {

using render::Rect;

namespace {
render::Color decoration_color(const EditorTheme& theme, DecorationColor color) {
    switch (color) {
        case DecorationColor::Accent: return theme.tab_accent;
        case DecorationColor::Error: return theme.diag_error;
        case DecorationColor::Warning: return theme.diag_warning;
        case DecorationColor::Info: return theme.diag_info;
        case DecorationColor::Hint: return theme.diag_hint;
    }
    return theme.tab_accent;
}
}

float EditorView::gutter_width() const {
    if (!options_.gutter) return std::round(measurer_->cell_width() * 0.5F);  // небольшой отступ слева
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

void EditorView::set_line_changes(std::vector<LineChange> changes) {
    if (changes == changes_) return;
    changes_ = std::move(changes);
    ++revision_;
}

void EditorView::paint_line_changes(render::Renderer& r, std::size_t first, std::size_t last) {
    if (changes_.empty()) return;
    const float cell = measurer_->cell_width();
    const float w = std::max(2.0F, std::round(cell * 0.35F));
    const float x = bounds_.x + gutter_width() - std::round(cell * 1.1F);
    const std::size_t lines = controller_->document().text().line_count();
    const auto top_of = [&](std::size_t line) {
        if (line >= lines) return controller_->line_top(lines - 1) + measurer_->line_height() - controller_->scroll_y();
        return controller_->line_top(line) - controller_->scroll_y();
    };
    auto it = std::ranges::lower_bound(changes_, first, std::less<>{},
                                       [](const LineChange& c) { return c.line + std::max<std::size_t>(c.count, 1); });
    for (; it != changes_.end() && it->line <= last + 1; ++it) {
        if (it->kind == LineChange::Kind::kDeleted) {
            // Удалённые строки — треугольник на границе строк.
            const float y = bounds_.y + top_of(it->line);
            const int h = std::max(6, static_cast<int>(std::round(cell * 0.9F)));
            for (int i = 0; i < h / 2; ++i) {
                const auto fi = static_cast<float>(i);
                r.fill_rect({x, y - (static_cast<float>(h) / 2) + fi, w + (fi * 1.2F), static_cast<float>(h) - (2 * fi)},
                            theme_.diff_deleted);
            }
            continue;
        }
        const float y0 = bounds_.y + top_of(it->line);
        const float y1 = bounds_.y + top_of(it->line + it->count);
        r.fill_rect({x, y0, w, std::max(1.0F, y1 - y0)},
                    it->kind == LineChange::Kind::kAdded ? theme_.diff_added : theme_.diff_modified);
    }
}

void EditorView::paint_underlines(render::Renderer& r, const LineLayout& layout, const Row& row, float y_in_line) {
    const auto& lines = controller_->underlines();
    if (lines.empty()) return;
    const std::size_t row_start = row.ls + row.rs;
    const std::size_t row_end = row.ls + row.re;
    const float cell = measurer_->cell_width();
    const float t = std::max(1.0F, std::round(cell * 0.11F));  // толщина
    const float step = std::max(2.0F, std::round(cell * 0.25F));
    for (const EditorController::Underline& u : lines) {
        // Пустой диапазон (место ошибки) — подчеркнуть один символ.
        const std::size_t end = u.range.end > u.range.start ? u.range.end : u.range.start + 1;
        if (end <= row_start || u.range.start > row_end || (u.range.start == row_end && !row.last)) continue;
        const float a = layout.x_of(std::clamp(u.range.start, row_start, row.le) - row.ls);
        float b = layout.x_of(std::min({end, row.le, row_end}) - row.ls);
        if (b <= a) b = a + cell;  // в конце строки — хотя бы ячейка
        render::Color c = theme_.diag_error;
        if (u.kind == 1) c = theme_.diag_warning;
        if (u.kind == 2) c = theme_.diag_info;
        if (u.kind >= 3) c = theme_.diag_hint;
        // Волна: короткие отрезки поочерёдно выше и ниже.
        const float y = row.top + y_in_line;
        const auto segments = static_cast<int>(std::ceil((b - a) / step));
        for (int i = 0; i < segments; ++i) {
            const float x = a + (static_cast<float>(i) * step);
            r.fill_rect({row.shift + x, y + ((i % 2 == 0) ? 0.0F : t), std::min(step, b - x), t}, c);
        }
    }
}

void EditorView::paint_decorations(render::Renderer& r, const LineLayout& layout, const Row& row,
                                   DecorationStyle style, float underline_y) {
    const auto row_start = row.ls + row.rs;
    const auto row_end = row.ls + row.re;
    for (const auto& decoration : controller_->decorations()) {
        const auto& range = decoration.range;
        if (decoration.style != style || range.end <= row_start || range.start > row_end ||
            (range.start == row_end && !row.last)) continue;
        const float a = layout.x_of(std::max(range.start, row_start) - row.ls);
        float b = layout.x_of(std::min(range.end, row_end) - row.ls);
        if (row.last && range.end > row.le) b = std::max(b, layout.width + (measurer_->cell_width() * 0.5F));
        if (b <= a) continue;
        auto color = decoration_color(theme_, decoration.color);
        if (style == DecorationStyle::Background) {
            color.a *= 0.2F;
            r.fill_rect({row.shift + a, row.top, b - a, row.height}, color);
        } else {
            const float thickness = std::max(1.0F, std::round(measurer_->cell_width() * 0.11F));
            r.fill_rect({row.shift + a, row.top + underline_y, b - a, thickness}, color);
        }
    }
}

void EditorView::paint_highlights(render::Renderer& r, const LineLayout& layout, const Row& row) {
    const auto& hl = controller_->highlights();
    const std::size_t row_start = row.ls + row.rs;
    const std::size_t row_end = row.ls + row.re;
    auto h = std::ranges::lower_bound(hl, row_start, std::less<>{}, &TextRange::end);
    for (; h != hl.end() && h->start < row_end + (row.last ? 1 : 0); ++h) {
        if (h->end <= row_start) continue;
        const float a = layout.x_of(std::max(h->start, row_start) - row.ls);
        const float b = layout.x_of(std::min({h->end, row.le, row_end}) - row.ls);
        if (b > a) r.fill_rect({row.shift + a, row.top, b - a, row.height}, theme_.find_match);
    }
}

void EditorView::paint_glyphs(const LineLayout& layout, const Row& row, float min_x, float max_x, float baseline) {
    // Отрезки раскраски, задевающие строку (отсортированы: ищем бинарно).
    const auto span_from = std::ranges::upper_bound(spans_, row.ls, std::less<>{}, &StyleSpan::end);
    for (const LineLayout::Glyph& g : layout.glyphs) {
        if (g.x < min_x - 0.01F) continue;
        if (g.x >= max_x) break;
        render::Color color = theme_.text;
        const std::size_t byte = row.ls + g.byte;
        const auto sp = std::ranges::upper_bound(span_from, spans_.end(), byte, std::less<>{}, &StyleSpan::end);
        if (sp != spans_.end() && sp->start <= byte) color = theme_.syntax[static_cast<std::size_t>(sp->style)];
        glyphs_->draw_glyph(measurer_->fonts().font(g.font), g.id, row.shift + g.x, row.top + baseline, g.y_offset, color);
    }
}

void EditorView::paint_whitespace(render::Renderer& r, std::string_view line, const LineLayout& layout,
                                   const Row& row, float min_x, float max_x) {
    const auto mode = controller_->options().draw_white_space;
    if (mode == WhitespaceMode::None) return;
    const auto selections = controller_->selections().all();
    auto selected = std::ranges::lower_bound(selections, row.ls + row.rs, std::less<>{},
                                             [](const Selection& s) { return s.end(); });
    const float cell = measurer_->cell_width();
    const float dot = std::max(1.0F, std::round(cell * 0.2F));
    const float thickness = std::max(1.0F, std::round(cell * 0.1F));
    const float y = std::round(row.top + (row.height * 0.55F));
    // Раскладка ограничена по длине; берём только её графемы и видимую часть ряда.
    auto caret = std::ranges::lower_bound(layout.carets, min_x, std::less<>{}, &LineLayout::Caret::x);
    if (caret != layout.carets.begin()) --caret;  // таб может пересекать левый край
    for (; caret != layout.carets.end(); ++caret) {
        const auto byte = std::size_t{caret->byte};
        if (caret->x >= max_x || byte >= row.re || byte >= line.size()) break;
        if (byte < row.rs || (line[byte] != ' ' && line[byte] != '\t')) continue;
        if (mode == WhitespaceMode::Selection) {
            const auto absolute = row.ls + byte;
            while (selected != selections.end() && selected->end() <= absolute) ++selected;
            if (selected == selections.end() || selected->start() > absolute) continue;
        }
        const auto next = std::next(caret);
        if (next == layout.carets.end()) break;
        const float left = row.shift + caret->x;
        const float width = next->x - caret->x;
        if (width <= 0) continue;
        if (line[byte] == ' ') {
            r.fill_rect({std::round(left + ((width - dot) / 2)), y, dot, dot}, theme_.whitespace);
        } else {
            // Стрелка строится прямоугольниками: доступность глифа в шрифте не нужна.
            const float pad = std::min(width / 4, cell * 0.3F);
            const float tip = std::round(left + width - pad);
            const float start = std::round(left + pad);
            r.fill_rect({start, y, std::max(thickness, tip - start), thickness}, theme_.whitespace);
            for (int step = 0; step < 3; ++step) {
                const float d = static_cast<float>(step) * thickness;
                if ((2 * d) > tip - start) break;
                r.fill_rect({tip - d, y - d, thickness, thickness}, theme_.whitespace);
                if (step > 0) r.fill_rect({tip - d, y + d, thickness, thickness}, theme_.whitespace);
            }
        }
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
    if (options_.gutter) {
        paint_gutter(r, first, last);
        paint_line_changes(r, first, last);
    } else {
        r.fill_rect({bounds_.x, bounds_.y, area.x - bounds_.x, bounds_.h}, theme_.background);
    }
    r.push_clip(area);

    const float caret_w = std::max(1.0F, std::round(m.cell_width * 0.12F));
    // Раскраска всего видимого диапазона — одним запросом на кадр.
    spans_.clear();
    if (styler_ && first <= last) styler_->styles(text, text.line_start(first), text.line_end(last), spans_);
    std::string line_text;
    for (std::size_t line = first; line <= last; ++line) {
        const std::size_t ls = text.line_start(line);
        const std::size_t le = text.line_end(line);
        const LineWrap& wrap = controller_->line_wrap(line);  // до layout(): wrap тоже раскладывает
        const std::size_t line_row = controller_->first_row(line);
        line_text = text.substr(ls, std::min<std::size_t>(le - ls, FontMeasurer::kMaxLayoutBytes + 4));
        const LineLayout& layout = measurer_->layout(line_text);

        // Выделения, задевающие строку: SelectionSet отсортирован — ищем бинарно
        // (на тысячах курсоров перебор всех выделений на каждую строку был бы заметен).
        const auto all = sels.all();
        const auto it = std::ranges::lower_bound(all, ls, std::less<>{}, [](const Selection& s) { return s.end(); });
        const auto on_line = [&](const auto& fn) {
            for (auto s = it; s != all.end() && s->start() <= le; ++s) fn(*s);
        };
        bool caret_on_line = false;
        on_line([&](const Selection& s) { caret_on_line = caret_on_line || (s.empty() && s.head >= ls && s.head <= le); });

        // Строка рисуется по визуальным рядам (без переноса — один ряд).
        for (std::size_t row = 0; row < wrap.rows(); ++row) {
            const float top = area.y + (static_cast<float>(line_row + row) * lh) - sy;
            if (top + lh < area.y) continue;
            if (top > area.bottom()) break;
            const bool last_row = row + 1 == wrap.rows();
            const std::size_t rs = wrap.starts[row];                           // байты ряда: [rs, re)
            const std::size_t re = last_row ? le - ls : wrap.starts[row + 1];  // (последний — до конца строки)
            const float row_x0 = wrap.start_x[row];
            const float row_x1 = last_row ? std::numeric_limits<float>::max() : wrap.start_x[row + 1];
            // x раскладки строки → x на экране.
            const float shift = area.x - sx - row_x0 + (row > 0 ? wrap.indent : 0);

            // 1) Подсветка строки с кареткой (под выделениями).
            if (caret_on_line && options_.highlight_current_line) r.fill_rect({area.x, top, area.w, lh}, theme_.current_line);

            const Row geom{ls, le, rs, re, last_row, top, shift, lh};
            paint_decorations(r, layout, geom, DecorationStyle::Background);
            // 2) Подсветка (совпадения поиска) — под выделениями.
            paint_highlights(r, layout, geom);

            // 3) Выделения в пределах ряда.
            on_line([&](const Selection& s) {
                if (s.empty() || s.end() <= ls + rs || s.start() > ls + re) return;
                if (!last_row && s.start() == ls + re) return;  // начинается со следующего ряда
                const float a = layout.x_of(std::max(s.start(), ls + rs) - ls);
                // Захваченный перевод строки показываем полуячейкой за концом последнего ряда.
                const float b = last_row && s.end() > le ? layout.width + (m.cell_width * 0.5F)
                                                         : layout.x_of(std::min(s.end(), ls + re) - ls);
                if (b > a) r.fill_rect({shift + a, top, b - a, lh}, theme_.selection);
            });

            // 4) Текст: глифы ряда, видимые по горизонтали.
            const float min_x = std::max(row_x0, sx + row_x0 - (row > 0 ? wrap.indent : 0) - (m.cell_width * 4));
            const float max_x = std::min(row_x1, sx + row_x0 + area.w);
            paint_glyphs(layout, geom, min_x, max_x, baseline_in_line);
            paint_whitespace(r, line_text, layout, geom, min_x, max_x);
            const float underline_y = baseline_in_line + std::round(m.descent * 0.6F);
            paint_decorations(r, layout, geom, DecorationStyle::Underline, underline_y);
            paint_underlines(r, layout, geom, underline_y);

            // 5) Каретки этого ряда.
            if (caret_visible) {
                on_line([&](const Selection& s) {
                    if (s.head < ls || s.head > le || wrap.row_of(s.head - ls, s.row_end) != row)
                        return;
                    r.fill_rect({std::round(shift + layout.x_of(s.head - ls)), top, caret_w, lh}, theme_.caret);
                });
            }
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
