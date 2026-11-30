// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/completion_popup.hpp"

#include <algorithm>
#include <cmath>

#include "core/utf8.hpp"
#include "ui/status_bar.hpp"

namespace b3ed::ui {

float CompletionPopup::row_height() const {
    return std::round(measurer_->line_height() * 1.3F);
}

void CompletionPopup::set_rows(std::vector<CompletionRow> rows) {
    rows_ = std::move(rows);
    selected_ = 0;
    scroll_ = 0;
    ++revision_;
}

void CompletionPopup::move_selection(int delta) {
    if (rows_.empty()) return;
    const auto n = static_cast<long long>(rows_.size());
    selected_ =
        static_cast<std::size_t>((((static_cast<long long>(selected_) + delta) % n) + n) % n);
    ensure_visible();
    ++revision_;
}

void CompletionPopup::move_page(int direction) {
    if (rows_.empty()) return;
    const auto next =
        static_cast<long long>(selected_) + (direction * static_cast<long long>(kMaxVisible - 1));
    selected_ =
        static_cast<std::size_t>(std::clamp(next, 0LL, static_cast<long long>(rows_.size()) - 1));
    ensure_visible();
    ++revision_;
}

void CompletionPopup::ensure_visible() {
    scroll_ = std::min(selected_, scroll_);
    if (selected_ >= scroll_ + kMaxVisible) scroll_ = selected_ - kMaxVisible + 1;
}

void CompletionPopup::place(const render::Rect& anchor, const render::Rect& window) {
    const float cell = measurer_->cell_width();
    float w = 0;
    for (const CompletionRow& r : rows_) {
        float rw = (cell * 6) + measurer_->layout(r.label).width;
        if (!r.detail.empty()) rw += (cell * 2) + measurer_->layout(r.detail).width;
        w = std::max(w, rw);
    }
    w = std::clamp(w, std::min(cell * 24, window.w), std::min(cell * kMaxWidthCells, window.w));
    const auto visible = static_cast<float>(std::min(rows_.size(), kMaxVisible));
    const float h = (visible * row_height()) + 2;
    const float x =
        std::clamp(anchor.x - (cell * 4), window.x, std::max(window.x, window.right() - w));
    float y = anchor.bottom() + 1;
    if (y + h > window.bottom() && anchor.y - h - 1 >= window.y) y = anchor.y - h - 1;
    set_bounds({std::round(x), std::round(y), std::round(w), std::round(h)});
}

bool CompletionPopup::on_mouse_down(const platform::MouseButtonEvent& e) {
    if (e.button != platform::MouseButton::Left) return true;
    const float rh = row_height();
    if (e.y < bounds().y + 1) return true;
    const auto row = static_cast<std::size_t>((e.y - bounds().y - 1) / rh) + scroll_;
    if (row < rows_.size()) {
        selected_ = row;
        ++revision_;
        if (on_click) on_click(row);
    }
    return true;
}

bool CompletionPopup::on_wheel(const platform::WheelEvent& e) {
    if (rows_.size() <= kMaxVisible) return true;
    const auto max_scroll = static_cast<long long>(rows_.size() - kMaxVisible);
    scroll_ = static_cast<std::size_t>(
        std::clamp(static_cast<long long>(scroll_) - std::lround(e.dy * 3), 0LL, max_scroll));
    ++revision_;
    return true;
}

void CompletionPopup::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    const EditorTheme& th = ctx.theme;
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float rh = row_height();
    const float baseline_in_row = std::round(((rh - (m.ascent + m.descent)) / 2) + m.ascent);
    ctx.renderer.fill_rect(b, th.panel_border);
    ctx.renderer.fill_rect({b.x + 1, b.y + 1, b.w - 2, b.h - 2}, th.panel_background);
    ctx.renderer.push_clip(b);
    const float kind_x = b.x + std::round(m.cell_width * 0.6F);
    const float text_x = b.x + std::round(m.cell_width * 5);
    for (std::size_t row = 0; row < kMaxVisible && scroll_ + row < rows_.size(); ++row) {
        const std::size_t i = scroll_ + row;
        const CompletionRow& r = rows_[i];
        const float top = b.y + 1 + (static_cast<float>(row) * rh);
        const float baseline = top + baseline_in_row;
        if (i == selected_) ctx.renderer.fill_rect({b.x + 1, top, b.w - 2, rh}, th.list_selected);
        measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, r.kind, m.cell_width * 4), kind_x, baseline,
                             th.dim_text);
        const float detail_w =
            r.detail.empty() ? 0 : std::min(measurer_->layout(r.detail).width, b.w * 0.45F);
        const float label_avail = b.right() - text_x - detail_w - (m.cell_width * 2);
        const std::string label = fit_text(*measurer_, r.label, label_avail);
        measurer_->draw_text(ctx.glyphs, label, text_x, baseline, th.text);
        if (!r.match.positions.empty()) {
            const LineLayout& layout = measurer_->layout(r.label);
            for (const std::size_t pos : r.match.positions) {
                if (pos >= label.size() || label.compare(0, pos + 1, r.label, 0, pos + 1) != 0)
                    continue;
                const std::size_t len = utf8::decode(r.label, pos).len;
                measurer_->draw_text(ctx.glyphs, r.label.substr(pos, len), text_x + layout.x_of(pos),
                                     baseline, th.list_match);
            }
        }
        if (!r.detail.empty()) {
            const std::string detail = fit_text(*measurer_, r.detail, detail_w);
            measurer_->draw_text(ctx.glyphs, detail,
                                 b.right() - measurer_->layout(detail).width - m.cell_width,
                                 baseline, th.dim_text);
        }
    }
    ctx.renderer.pop_clip();
}

}  // namespace b3ed::ui
