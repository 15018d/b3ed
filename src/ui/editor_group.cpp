// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/editor_group.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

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

void EditorGroup::set_empty_hint(std::vector<std::string> lines) {
    if (lines == empty_hint_) return;
    empty_hint_ = std::move(lines);
    request_redraw();
}

void EditorGroup::show_active() {
    for (EditorWidget* e : order_) e->set_visible(e == active());
    layout();
}

void EditorGroup::layout() {
    const render::Rect& b = bounds();
    const float th =
        order_.empty() ? 0 : tabs_->preferred_height();  // пустая группа — без полосы вкладок
    tabs_->set_visible(!order_.empty());
    tabs_->set_bounds({b.x, b.y, b.w, th});
    if (EditorWidget* a = active()) a->set_bounds({b.x, b.y + th, b.w, std::max(0.0F, b.h - th)});
}

void EditorGroup::paint(PaintContext& ctx) {
    if (order_.empty()) {
        const render::Rect& b = bounds();
        ctx.renderer.fill_rect(b, ctx.theme.background);
        const render::Font& font = measurer_->font();
        const float lh = std::round(measurer_->line_height() * 1.6F);
        float y = b.y + std::round((b.h - (lh * static_cast<float>(empty_hint_.size()))) / 2) +
                  font.metrics().ascent;
        for (const std::string& line : empty_hint_) {
            const float w = measurer_->layout(line).width;
            measurer_->draw_text(ctx.glyphs, line, b.x + std::round((b.w - w) / 2), y,
                                 ctx.theme.dim_text);
            y += lh;
        }
        return;
    }
    paint_children(ctx);
}

}  // namespace b3ed::ui
