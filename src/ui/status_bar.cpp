// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/status_bar.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace b3ed::ui {

float StatusBar::preferred_height() const { return std::round(measurer_->line_height() * 1.25F); }

std::string fit_text(FontMeasurer& measurer, const std::string& text, float max_width) {
    if (measurer.layout(text).width <= max_width) return text;
    static constexpr std::string_view kEllipsis = "…";
    const float ell = measurer.layout(kEllipsis).width;
    const std::size_t cut = measurer.layout(text).hit(std::max(0.0F, max_width - ell));
    return text.substr(0, cut) + std::string(kEllipsis);
}

void StatusBar::set(std::string left, std::string message, std::vector<Field> right, bool error) {
    if (left == left_ && message == message_ && right == right_ && error == error_) return;
    left_ = std::move(left);
    message_ = std::move(message);
    if (right != right_) {
        right_ = std::move(right);
        layout();
    }
    error_ = error;
    request_redraw();
}

void StatusBar::layout() {
    const auto& b = bounds();
    const float pad = std::max(5.0F, std::round(measurer_->line_height() / 3));
    right_bounds_.assign(right_.size(), {});
    right_start_ = b.right() - pad;
    for (auto i = right_.size(); i > 0; --i) {
        const auto& field = right_[i - 1];
        const float arrow = field.action == Action::kNone ? 0.0F : pad * 2;
        const float text_width = std::ceil(measurer_->layout(field.text).width);
        const float width = std::min(text_width, b.w * 0.24F) + (pad * 2) + arrow;
        if (right_start_ - width < b.x + (b.w * 0.30F)) break;
        right_start_ -= width;
        right_bounds_[i - 1] = {right_start_, b.y, width, b.h};
    }
}

StatusBar::Action StatusBar::action_at(float x, float y) const {
    if (!contains(x, y)) return Action::kNone;
    for (std::size_t i = 0; i < right_bounds_.size(); ++i) {
        const auto& r = right_bounds_[i];
        if (!r.empty() && r.x <= x && x < r.right()) return right_[i].action;
    }
    return Action::kNone;
}

bool StatusBar::on_mouse_down(const platform::MouseButtonEvent& e) {
    if (e.button != platform::MouseButton::Left) return false;
    pressed_ = action_at(e.x, e.y);
    return pressed_ != Action::kNone;
}

void StatusBar::on_mouse_up(const platform::MouseButtonEvent& e) {
    const auto action = std::exchange(pressed_, Action::kNone);
    if (action != Action::kNone && action_at(e.x, e.y) == action && on_action) on_action(action);
}

void StatusBar::on_hover(const platform::MouseMoveEvent& e) {
    const auto action = action_at(e.x, e.y);
    if (action == hovered_) return;
    hovered_ = action;
    request_redraw();
}

void StatusBar::on_hover_leave() {
    if (hovered_ == Action::kNone) return;
    hovered_ = Action::kNone;
    request_redraw();
}

void StatusBar::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    ctx.renderer.fill_rect(b, ctx.theme.status_background);
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float baseline = b.y + std::round(((b.h - (m.ascent + m.descent)) / 2) + m.ascent);
    const float pad = std::max(5.0F, std::round(m.line_height / 3));
    const float left_width = std::max(0.0F, std::min(b.w * 0.38F, right_start_ - b.x) - (pad * 2));
    const std::string left = fit_text(*measurer_, left_, left_width);
    if (left_width > 0 && !left.empty()) {
        ctx.renderer.push_clip({b.x + pad, b.y, left_width, b.h});
        measurer_->draw_text(ctx.glyphs, left, b.x + pad, baseline, ctx.theme.status_text);
        ctx.renderer.pop_clip();
    }
    for (std::size_t i = 0; i < right_.size(); ++i) {
        const auto& r = right_bounds_[i];
        if (r.empty()) continue;
        const auto& field = right_[i];
        const bool action = field.action != Action::kNone;
        if (action && field.action == hovered_) ctx.renderer.fill_rect(r, ctx.theme.tab_hover_background);
        const float width = r.w - (pad * (action ? 4.0F : 2.0F));
        ctx.renderer.push_clip(r);
        measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, field.text, width), r.x + pad, baseline,
                             action ? ctx.theme.tab_active_text : ctx.theme.status_text);
        if (action) measurer_->draw_text(ctx.glyphs, "▾", r.right() - (pad * 2), baseline, ctx.theme.dim_text);
        ctx.renderer.pop_clip();
    }

    const float msg_x = b.x + pad + std::min(left_width, measurer_->layout(left).width) + (pad * 2);
    const float msg_w = right_start_ - pad - msg_x;
    if (!message_.empty() && msg_w > pad) {
        ctx.renderer.push_clip({msg_x, b.y, msg_w, b.h});
        measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, message_, msg_w), msg_x, baseline,
                             error_ ? ctx.theme.status_error : ctx.theme.status_text);
        ctx.renderer.pop_clip();
    }
}

}  // namespace b3ed::ui
