// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/status_bar.hpp"

#include <cmath>
#include <utility>

namespace b3ed::ui {

std::string fit_text(FontMeasurer& measurer, const std::string& text, float max_width) {
    if (measurer.layout(text).width <= max_width) return text;
    static constexpr std::string_view kEllipsis = "…";
    const float ell = measurer.layout(std::string(kEllipsis)).width;
    const std::size_t cut = measurer.layout(text).hit(std::max(0.0F, max_width - ell));
    return text.substr(0, cut) + std::string(kEllipsis);
}

void StatusBar::set(std::string left, std::string message, std::string right, bool error) {
    if (left == left_ && message == message_ && right == right_ && error == error_) return;
    left_ = std::move(left);
    message_ = std::move(message);
    right_ = std::move(right);
    error_ = error;
    request_redraw();
}

void StatusBar::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    ctx.renderer.fill_rect(b, ctx.theme.status_background);
    const render::Font& font = ctx.measurer.font();
    const render::FontMetrics& m = font.metrics();
    const float baseline = b.y + std::round(((b.h - (m.ascent + m.descent)) / 2) + m.ascent);
    const float pad = m.cell_width;
    // Ширины — по настоящей раскладке (запасные шрифты, лигатуры), не по числу символов.
    const float left_w = ctx.measurer.layout(left_).width;
    const float right_w = ctx.measurer.layout(right_).width;
    ctx.measurer.draw_text(ctx.glyphs, left_, b.x + pad, baseline, ctx.theme.status_text);
    ctx.measurer.draw_text(ctx.glyphs, right_, b.right() - right_w - pad, baseline, ctx.theme.status_text);

    const float msg_x = b.x + left_w + (pad * 4);
    const float msg_w = b.right() - right_w - (pad * 3) - msg_x;
    if (!message_.empty() && msg_w > pad * 4) {
        ctx.renderer.push_clip({msg_x, b.y, msg_w, b.h});
        ctx.measurer.draw_text(ctx.glyphs, fit_text(ctx.measurer, message_, msg_w), msg_x, baseline,
                             error_ ? ctx.theme.status_error : ctx.theme.status_text);
        ctx.renderer.pop_clip();
    }
}

}  // namespace b3ed::ui
