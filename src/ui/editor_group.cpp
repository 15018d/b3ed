// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/editor_group.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "ui/status_bar.hpp"

namespace b3ed::ui {

EditorGroup::EditorGroup(FontMeasurer& measurer)
    : measurer_(&measurer), tabs_(add_child(std::make_unique<TabBar>(measurer))) {
    tabs_->on_select = [this](std::size_t i) { activate_index(i); };
    tabs_->on_close = [this](std::size_t i) {
        if (i < order_.size() && on_close_requested) on_close_requested(*order_[i]);
    };
    tabs_->on_new = [this] {
        if (on_new_requested) on_new_requested();
    };
    tabs_->on_drag = [this](std::size_t i, float x, float y) {
        if (i < order_.size() && on_tab_drag) on_tab_drag(*order_[i], x, y);
    };
    tabs_->on_drop = [this](std::size_t i, float x, float y) {
        if (i < order_.size() && on_tab_drop) on_tab_drop(*order_[i], x, y);
    };
}

EditorWidget& EditorGroup::add(std::unique_ptr<EditorWidget> editor,
                               std::optional<std::size_t> index, bool activate_now) {
    EditorWidget* raw = add_child(std::move(editor));
    std::size_t at = active() ? index_of(*active()).value_or(order_.size() - 1) + 1 : order_.size();
    if (index) at = std::min(*index, order_.size());
    order_.insert(order_.begin() + static_cast<std::ptrdiff_t>(at), raw);
    mru_.push_back(raw);  // activate переставит в начало
    if (activate_now) {
        activate(*raw);
    } else {
        raw->set_visible(active() == raw);
        refresh_tabs();
        layout();
    }
    return *raw;
}

void EditorGroup::move(EditorWidget& editor, std::size_t index) {
    const auto from = index_of(editor);
    if (!from) return;
    std::size_t to = std::min(index, order_.size());
    if (to > *from) --to;  // после изъятия вкладки места справа сдвигаются
    if (to == *from) return;
    order_.erase(order_.begin() + static_cast<std::ptrdiff_t>(*from));
    order_.insert(order_.begin() + static_cast<std::ptrdiff_t>(to), &editor);
    refresh_tabs();
}

std::unique_ptr<EditorWidget> EditorGroup::remove(EditorWidget& editor) {
    if (!index_of(editor)) return nullptr;
    std::erase(order_, &editor);
    std::erase(mru_, &editor);
    std::unique_ptr<EditorWidget> out(dynamic_cast<EditorWidget*>(remove_child(editor).release()));
    if (EditorWidget* next = active()) {
        activate(*next);
    } else {
        refresh_tabs();
        layout();
    }
    return out;
}

void EditorGroup::activate(EditorWidget& editor) {
    if (!index_of(editor)) return;
    std::erase(mru_, &editor);
    mru_.insert(mru_.begin(), &editor);
    show_active();
    refresh_tabs();
    if (host()) host()->set_focus(&editor);
}

void EditorGroup::activate_index(std::size_t index) {
    if (index < order_.size()) activate(*order_[index]);
}

void EditorGroup::cycle(int delta) {
    if (order_.size() < 2 || !active()) return;
    const auto n = static_cast<long long>(order_.size());
    const auto cur = static_cast<long long>(index_of(*active()).value_or(0));
    activate_index(static_cast<std::size_t>((((cur + delta) % n) + n) % n));
}

std::optional<std::size_t> EditorGroup::index_of(const EditorWidget& editor) const {
    const auto it = std::ranges::find(order_, &editor);
    if (it == order_.end()) return std::nullopt;
    return static_cast<std::size_t>(it - order_.begin());
}

void EditorGroup::refresh_tabs() {
    std::vector<TabInfo> infos;
    infos.reserve(order_.size());
    for (const EditorWidget* e : order_)
        infos.push_back(provider_ ? provider_(*e)
                                  : TabInfo{.title = "untitled", .detail = {}, .modified = false});
    tabs_->set_tabs(std::move(infos), active() ? index_of(*active()).value_or(0) : 0);
}

void EditorGroup::set_start_actions(std::vector<StartAction> actions) {
    if (actions == start_actions_) return;
    start_actions_ = std::move(actions);
    start_selection_.reset();
    pressed_.reset();
    hovered_.reset();
    layout();
    request_redraw();
}

void EditorGroup::move_start_selection(int direction) {
    if (!empty() || start_actions_.empty()) return;
    if (!start_selection_)
        start_selection_ = direction > 0 ? 0 : start_actions_.size() - 1;
    else if (direction > 0)
        start_selection_ = (*start_selection_ + 1) % start_actions_.size();
    else
        start_selection_ = (*start_selection_ + start_actions_.size() - 1) % start_actions_.size();
    request_redraw();
}

void EditorGroup::accept_start_action() {
    if (!empty() || !start_selection_ || *start_selection_ >= start_actions_.size()) return;
    if (on_start_action) on_start_action(start_actions_[*start_selection_].command);
}

void EditorGroup::set_disk_notice(DiskNotice notice) {
    if (notice == disk_notice_) return;
    disk_notice_ = notice;
    pressed_.reset();
    hovered_.reset();
    layout();
    request_redraw();
}

std::optional<std::size_t> EditorGroup::action_at(float x, float y) const {
    const auto hit = [&](const render::Rect& rect) {
        return !rect.empty() && rect.x <= x && x < rect.right() && rect.y <= y && y < rect.bottom();
    };
    if (!empty()) return hit(compare_bounds_) ? std::optional<std::size_t>{0} : std::nullopt;
    for (std::size_t i = 0; i < start_bounds_.size(); ++i)
        if (hit(start_bounds_[i])) return i;
    return std::nullopt;
}

bool EditorGroup::on_mouse_down(const platform::MouseButtonEvent& e) {
    if (on_clicked) on_clicked();
    if (e.button != platform::MouseButton::Left) return false;
    pressed_ = action_at(e.x, e.y);
    return pressed_.has_value();
}

void EditorGroup::on_mouse_up(const platform::MouseButtonEvent& e) {
    const auto action = std::exchange(pressed_, std::nullopt);
    if (!action || action != action_at(e.x, e.y)) return;
    if (auto* editor = active()) {
        if (on_compare) on_compare(*editor);
    } else if (on_start_action && *action < start_actions_.size()) {
        on_start_action(start_actions_[*action].command);
    }
}

void EditorGroup::on_hover(const platform::MouseMoveEvent& e) {
    const auto action = action_at(e.x, e.y);
    if (hovered_ == action) return;
    hovered_ = action;
    request_redraw();
}

void EditorGroup::on_hover_leave() {
    if (!hovered_) return;
    hovered_.reset();
    request_redraw();
}

void EditorGroup::show_active() {
    pressed_.reset();
    hovered_.reset();
    start_selection_.reset();
    for (EditorWidget* e : order_) e->set_visible(e == active());
    layout();
}

void EditorGroup::layout() {
    const auto& b = bounds();
    const float cell = measurer_->cell_width();
    const float th = empty() ? 0 : tabs_->preferred_height();
    tabs_->set_visible(!empty());
    tabs_->set_bounds({b.x, b.y, b.w, th});
    start_bounds_.clear();
    notice_bounds_ = {};
    compare_bounds_ = {};
    if (auto* editor = active()) {
        float top = b.y + th;
        if (disk_notice_ != DiskNotice::None) {
            const float row = std::round(measurer_->line_height() * 1.65F);
            const float button = std::min(b.w, measurer_->layout("Compare with Disk").width + (cell * 3));
            const bool stack = disk_notice_ == DiskNotice::Changed && (button + (cell * 23) > b.w);
            notice_bounds_ = {b.x, top, b.w, stack ? row * 2 : row};
            if (disk_notice_ == DiskNotice::Changed)
                compare_bounds_ = {b.right() - button, top + (stack ? row : 0), button, row};
            top = notice_bounds_.bottom();
        }
        editor->set_bounds({b.x, top, b.w, std::max(0.0F, b.bottom() - top)});
        return;
    }
    const float row = std::round(measurer_->line_height() * 1.8F);
    const float gap = std::round(row / 6);
    const float width = std::min(b.w, cell * 40);
    const float total = static_cast<float>(start_actions_.size()) * (row + gap);
    float y = b.y + std::max(0.0F, std::round((b.h - total) / 2));
    for (std::size_t i = 0; i < start_actions_.size(); ++i) {
        start_bounds_.push_back({b.x + std::round((b.w - width) / 2), y, width, row});
        y += row + gap;
    }
}

void EditorGroup::paint(PaintContext& ctx) {
    const auto& b = bounds();
    const auto& th = ctx.theme;
    const auto& metrics = measurer_->font().metrics();
    const float pad = std::round(metrics.cell_width);
    const auto baseline = [&](const render::Rect& r) {
        return r.y + std::round((r.h - metrics.ascent - metrics.descent) / 2) + metrics.ascent;
    };
    if (empty()) {
        ctx.renderer.fill_rect(b, th.background);
        ctx.renderer.push_clip(b);
        for (std::size_t i = 0; i < start_bounds_.size(); ++i) {
            const auto& r = start_bounds_[i];
            const auto& action = start_actions_[i];
            const bool selected = focused() && start_selection_ == i;
            const auto background = hovered_ == i ? th.tab_hover_background : th.panel_background;
            ctx.renderer.fill_rect(r, selected ? th.list_selected : background);
            if (selected) ctx.renderer.fill_rect({r.x, r.y, 2, r.h}, th.tab_accent);
            const float shortcut = measurer_->layout(action.shortcut).width;
            const bool show_shortcut = r.w >= measurer_->layout(action.title).width + shortcut + (pad * 4);
            const auto title = fit_text(*measurer_, action.title, r.w - (pad * 2));
            measurer_->draw_text(ctx.glyphs, title, r.x + pad, baseline(r), th.text);
            if (show_shortcut)
                measurer_->draw_text(ctx.glyphs, action.shortcut, r.right() - pad - shortcut, baseline(r),
                                     selected ? th.text : th.status_text);
        }
        ctx.renderer.pop_clip();
        return;
    }
    paint_children(ctx);
    if (notice_bounds_.empty()) return;

    ctx.renderer.push_clip(notice_bounds_);
    ctx.renderer.fill_rect(notice_bounds_, th.panel_background);
    ctx.renderer.fill_rect({b.x, notice_bounds_.y, 2, notice_bounds_.h}, th.diag_warning);
    auto label = notice_bounds_;
    if (!compare_bounds_.empty()) {
        label.h = compare_bounds_.h;
        if (compare_bounds_.y == label.y) label.w -= compare_bounds_.w;
        auto button = compare_bounds_;
        button.x += pad / 2;
        button.w = std::max(0.0F, button.w - pad);
        button.y += 3;
        button.h = std::max(0.0F, button.h - 6);
        ctx.renderer.fill_rect(button, hovered_ ? th.list_selected : th.tab_hover_background);
        measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, "Compare with Disk", button.w - pad),
                             button.x + (pad / 2), baseline(button), th.text);
    }
    const std::string message = disk_notice_ == DiskNotice::Deleted ? "File deleted on disk" : "File changed on disk";
    measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, message, label.w - (pad * 2)),
                         label.x + pad, baseline(label), th.text);
    ctx.renderer.pop_clip();
}

}  // namespace b3ed::ui
