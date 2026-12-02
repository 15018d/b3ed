// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/tree_view.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

#include "ui/status_bar.hpp"

namespace b3ed::ui {
namespace {

constexpr std::string_view kCollapsed = "▸";
constexpr std::string_view kExpanded = "▾";
constexpr float kDragThresholdCells = 0.6F;

char ascii_lower(char c) noexcept { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

}  // namespace

float TreeView::row_height() const { return std::round(measurer_->line_height() * 1.35F); }

std::size_t TreeView::page_rows() const {
    return std::max<std::size_t>(1, static_cast<std::size_t>(bounds().h / row_height()) - 1);
}

void TreeView::set_rows(std::vector<TreeRow> rows) {
    if (rows == rows_) return;
    rows_ = std::move(rows);
    has_icons_ = std::ranges::any_of(rows_, [](const TreeRow& row) { return row.icon.has_value(); });
    if (selected_ && *selected_ >= rows_.size()) selected_ = rows_.empty() ? std::nullopt : std::optional(rows_.size() - 1);
    if (hover_ && *hover_ >= rows_.size()) hover_.reset();
    if (drop_target_ && *drop_target_ >= rows_.size()) drop_target_.reset();
    clamp_scroll();
    request_redraw();
}

void TreeView::set_empty_hint(std::vector<std::string> lines) {
    if (lines == empty_hint_) return;
    empty_hint_ = std::move(lines);
    request_redraw();
}

void TreeView::select(std::size_t index) {
    if (index >= rows_.size()) return;
    selected_ = index;
    ensure_visible(index);
    request_redraw();
}

void TreeView::move_selection(int delta) {
    if (rows_.empty()) return;
    if (!selected_) {
        select(delta > 0 ? 0 : rows_.size() - 1);
        return;
    }
    const auto next = std::clamp(static_cast<long long>(*selected_) + delta, 0LL, static_cast<long long>(rows_.size()) - 1);
    select(static_cast<std::size_t>(next));
}

void TreeView::move_page(int direction) { move_selection(direction * static_cast<int>(page_rows())); }

void TreeView::select_edge(bool last) {
    if (!rows_.empty()) select(last ? rows_.size() - 1 : 0);
}

void TreeView::ensure_visible(std::size_t index) {
    const float rh = row_height();
    const float top = static_cast<float>(index) * rh;
    scroll_ = std::min(scroll_, top);
    if (top + rh > scroll_ + bounds().h) scroll_ = top + rh - bounds().h;
    clamp_scroll();
}

void TreeView::clamp_scroll() {
    const float content = static_cast<float>(rows_.size()) * row_height();
    scroll_ = std::clamp(scroll_, 0.0F, std::max(0.0F, content - bounds().h));
}

void TreeView::layout() { clamp_scroll(); }

std::optional<std::size_t> TreeView::row_at(float y) const {
    if (y < bounds().y) return std::nullopt;
    const auto i = static_cast<std::size_t>((y - bounds().y + scroll_) / row_height());
    if (i >= rows_.size()) return std::nullopt;
    return i;
}

render::Rect TreeView::row_rect(std::size_t row) const {
    const float rh = row_height();
    return {bounds().x, bounds().y + (static_cast<float>(row) * rh) - scroll_, bounds().w, rh};
}

std::optional<std::size_t> TreeView::row_at_point(float x, float y) const {
    if (!contains(x, y)) return std::nullopt;
    return row_at(y);
}

void TreeView::set_drop_target(std::optional<std::size_t> row) {
    if (row == drop_target_) return;
    drop_target_ = row;
    request_redraw();
}

bool TreeView::on_mouse_down(const platform::MouseButtonEvent& e) {
    const auto i = row_at(e.y);
    if (!i) return true;
    selected_ = i;
    request_redraw();
    if (e.button == platform::MouseButton::Right) {
        if (on_context_menu) on_context_menu(*i, e.x, e.y);
    } else if (e.button == platform::MouseButton::Left) {
        press_ = Press{.row = *i, .x = e.x, .y = e.y, .dragging = false};
    }
    return true;
}

void TreeView::on_mouse_drag(const platform::MouseMoveEvent& e) {
    if (!press_ || press_->row >= rows_.size()) return;
    if (!press_->dragging) {
        const float threshold = measurer_->cell_width() * kDragThresholdCells;
        if (std::abs(e.x - press_->x) < threshold && std::abs(e.y - press_->y) < threshold) return;
        press_->dragging = true;
    }
    if (on_drag) on_drag(press_->row, e.x, e.y);
}

void TreeView::on_mouse_up(const platform::MouseButtonEvent& e) {
    const std::optional<Press> press = std::exchange(press_, std::nullopt);
    if (!press || press->row >= rows_.size()) return;
    if (press->dragging) {
        if (on_drop) on_drop(press->row, e.x, e.y);
        return;
    }
    // Щелчок (без перетаскивания): каталог — раскрыть/свернуть, файл — открыть.
    if (rows_[press->row].expandable) {
        if (on_toggle) on_toggle(press->row);
    } else if (on_activate) {
        on_activate(press->row);
    }
}

bool TreeView::on_wheel(const platform::WheelEvent& e) {
    scroll_ -= e.dy * row_height() * 3;
    clamp_scroll();
    request_redraw();
    return true;
}

bool TreeView::on_text(std::string_view text) {
    // Набор буквы — к следующей строке, начинающейся с неё (как в проводниках).
    if (rows_.empty() || text.empty()) return true;
    const char c = ascii_lower(text.front());
    const std::size_t start = selected_ ? *selected_ + 1 : 0;
    for (std::size_t k = 0; k < rows_.size(); ++k) {
        const std::size_t i = (start + k) % rows_.size();
        if (!rows_[i].label.empty() && ascii_lower(rows_[i].label.front()) == c) {
            select(i);
            break;
        }
    }
    return true;
}

void TreeView::on_hover(const platform::MouseMoveEvent& e) {
    const auto i = row_at(e.y);
    if (i == hover_) return;
    hover_ = i;
    request_redraw();
}

void TreeView::on_hover_leave() {
    if (!hover_) return;
    hover_.reset();
    request_redraw();
}

void TreeView::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    const EditorTheme& th = ctx.theme;
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    ctx.renderer.fill_rect(b, th.sidebar_background);
    ctx.renderer.push_clip(b);
    const float rh = row_height();
    const float baseline_in_row = std::round(((rh - (m.ascent + m.descent)) / 2) + m.ascent);
    if (rows_.empty()) {
        float y = b.y + rh;
        for (const std::string& line : empty_hint_) {
            measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, line, b.w - (m.cell_width * 2)), b.x + m.cell_width, y + baseline_in_row,
                                 th.dim_text);
            y += rh;
        }
    }
    const float indent = std::round(m.cell_width * 1.6F);
    const auto first = static_cast<std::size_t>(scroll_ / rh);
    for (std::size_t i = first; i < rows_.size(); ++i) {
        const float top = b.y + (static_cast<float>(i) * rh) - scroll_;
        if (top > b.bottom()) break;
        const TreeRow& r = rows_[i];
        if (drop_target_ == i) {
            render::Color c = th.tab_accent;
            c.a = 0.3F;
            ctx.renderer.fill_rect({b.x, top, b.w, rh}, c);
        } else if (selected_ == i) {
            ctx.renderer.fill_rect({b.x, top, b.w, rh}, focused() ? th.list_selected : th.sidebar_selected_inactive);
        } else if (hover_ == i) {
            ctx.renderer.fill_rect({b.x, top, b.w, rh}, th.tab_hover_background);
        } else if (r.current) {
            render::Color fill = th.tab_accent;
            fill.a = 0.12F;
            ctx.renderer.fill_rect({b.x, top, b.w, rh}, fill);
        }
        if (r.current)
            ctx.renderer.fill_rect({b.x, top + 2, 2, rh - 4}, th.tab_accent);
        const float marker_space = r.contains_current ? m.cell_width : 0.0F;
        if (r.contains_current)
            ctx.renderer.fill_rect({b.right() - (m.cell_width * 1.5F), top + std::round((rh - 4) / 2), 4, 4},
                                   th.tab_accent);
        const float x = b.x + std::round(m.cell_width * 0.8F) + (static_cast<float>(r.depth) * indent);
        const float baseline = top + baseline_in_row;
        if (r.expandable)
            measurer_->draw_text(ctx.glyphs, std::string(r.expanded ? kExpanded : kCollapsed), x, baseline, th.dim_text);
        float label_x = x + std::round(m.cell_width * 1.6F);
        if (has_icons_) {
            const float icon_width = std::ceil(font.size() * 1.25F);
            if (r.icon) icon_painter_.paint(ctx, *r.icon, {label_x, top, icon_width, rh});
            label_x += icon_width + std::round(m.cell_width * 0.45F);
        }
        render::Color color = r.current ? th.tab_active_text : th.sidebar_text;
        switch (r.decoration) {
            case TreeDecoration::kNone: break;
            case TreeDecoration::kModified: color = th.git_modified; break;
            case TreeDecoration::kAdded: color = th.git_added; break;
            case TreeDecoration::kIgnored: color = th.git_ignored; break;
            case TreeDecoration::kConflict: color = th.git_conflict; break;
        }
        measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, r.label, b.right() - label_x - m.cell_width - marker_space), label_x, baseline,
                             color);
    }
    ctx.renderer.pop_clip();
}

void Splitter::on_hover(const platform::MouseMoveEvent& /*e*/) {
    if (hover_) return;
    hover_ = true;
    request_redraw();
}

void Splitter::on_hover_leave() {
    hover_ = false;
    request_redraw();
}

void Splitter::paint(PaintContext& ctx) {
    ctx.renderer.fill_rect(bounds(), hover_ ? ctx.theme.tab_accent : ctx.theme.tab_separator);
}

}  // namespace b3ed::ui
