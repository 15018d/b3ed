// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/widget.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <utility>

#include "ui/status_bar.hpp"
namespace b3ed::ui {

// ------------------------------------------------------------------- Widget

void Widget::set_bounds(const render::Rect& r) {
    bounds_ = r;
    layout();
    request_redraw();
}

void Widget::set_visible(bool v) {
    if (v == visible_) return;
    visible_ = v;
    if (!v && host_) host_->cancel_mouse(*this);
    request_redraw();
}

bool Widget::contains(float x, float y) const noexcept {
    return x >= bounds_.x && x < bounds_.right() && y >= bounds_.y && y < bounds_.bottom();
}

Widget* Widget::attach(std::unique_ptr<Widget> child) {
    child->parent_ = this;
    child->set_host(host_);
    children_.push_back(std::move(child));
    return children_.back().get();
}

std::unique_ptr<Widget> Widget::remove_child(Widget& child) {
    const auto it = std::ranges::find_if(children_, [&](const auto& c) { return c.get() == &child; });
    if (it == children_.end()) return nullptr;
    if (host_) host_->forget(child);
    std::unique_ptr<Widget> removed = std::move(*it);
    children_.erase(it);
    removed->parent_ = nullptr;
    removed->set_host(nullptr);
    request_redraw();
    return removed;
}

bool Widget::is_within(const Widget& ancestor) const noexcept {
    for (const Widget* w = this; w; w = w->parent_)
        if (w == &ancestor) return true;
    return false;
}

void Widget::set_host(WidgetHost* host) {
    host_ = host;
    for (const auto& c : children_) c->set_host(host);
}

Widget* Widget::hit_test(float x, float y) {
    if (!visible_ || !contains(x, y)) return nullptr;
    // Последний ребёнок — верхний: проверяем в обратном порядке.
    for (const auto& child : std::views::reverse(children_)) {
        if (auto* hit = child->hit_test(x, y)) return hit;
    }
    return this;
}

void Widget::paint(PaintContext& ctx) { paint_children(ctx); }

void Widget::paint_children(PaintContext& ctx) {
    for (const auto& c : children_)
        if (c->visible()) c->paint(ctx);
}

bool Widget::focused() const noexcept { return host_ && host_->focus() == this; }

void Widget::request_redraw() const {
    if (host_) host_->request_redraw();
}

// --------------------------------------------------------------- WidgetHost

namespace {

template <class Fn>
void for_each_widget(Widget& w, const Fn& fn) {
    fn(w);
    for (const auto& c : w.children()) for_each_widget(*c, fn);
}

template <class Fn>
void for_each_widget(const Widget& w, const Fn& fn) {
    fn(w);
    for (const auto& c : w.children()) for_each_widget(static_cast<const Widget&>(*c), fn);
}

// Ближайший предок (или сам), который может принять фокус.
Widget* focus_target(Widget* w) {
    while (w && !w->focusable()) w = w->parent();
    return w;
}

}  // namespace

WidgetHost::WidgetHost(std::unique_ptr<Widget> root) : root_(std::move(root)) { root_->set_host(this); }

void WidgetHost::show_overlay(Widget& overlay, OutsideClick on_outside_click) {
    cancel_mouse();
    overlay_ = &overlay;
    on_outside_click_ = std::move(on_outside_click);
    overlay.set_host(this);
    overlay.set_visible(true);
    request_redraw();
}

void WidgetHost::hide_overlay() {
    if (!overlay_) return;
    cancel_mouse(*overlay_);
    if (hovered_ && hovered_->is_within(*overlay_)) {
        hovered_->on_hover_leave();
        hovered_ = nullptr;
    }
    if (focus_ && focus_->is_within(*overlay_)) set_focus(nullptr);
    overlay_->set_visible(false);
    overlay_ = nullptr;
    on_outside_click_ = nullptr;
    request_redraw();
}

void WidgetHost::add_popup(Widget& popup) {
    if (has_popup(popup)) return;
    popups_.push_back(&popup);
    popup.set_host(this);
    popup.set_visible(true);
    request_redraw();
}

void WidgetHost::remove_popup(Widget& popup) {
    if (!has_popup(popup)) return;
    std::erase(popups_, &popup);
    cancel_mouse(popup);
    if (hovered_ && hovered_->is_within(popup)) {
        hovered_->on_hover_leave();
        hovered_ = nullptr;
    }
    popup.set_visible(false);
    request_redraw();
}

bool WidgetHost::has_popup(const Widget& popup) const { return std::ranges::find(popups_, &popup) != popups_.end(); }

Widget* WidgetHost::hit(float x, float y) const {
    for (Widget* p : std::views::reverse(popups_))
        if (Widget* h = p->hit_test(x, y)) return h;
    return root_->hit_test(x, y);
}

bool WidgetHost::can_capture(const Widget& widget) const {
    if (widget.host() != this || (overlay_ && !widget.is_within(*overlay_))) return false;
    for (const Widget* at = &widget; at; at = at->parent())
        if (!at->visible()) return false;
    return true;
}

void WidgetHost::set_focus(Widget* w) {
    if (w == focus_) return;
    Widget* old = std::exchange(focus_, w);
    if (old) old->on_focus_changed(false);
    if (focus_) focus_->on_focus_changed(true);
    request_redraw();
}

bool WidgetHost::mouse_button(const platform::MouseButtonEvent& e) {
    pointer_ = PointerPosition{e.x, e.y};
    // Дополнительная кнопка не завершает жест и не запускает действие под курсором.
    if (captured_ && e.button != captured_button_) return true;
    if (!e.down) {
        if (Widget* c = std::exchange(captured_, nullptr)) {
            c->on_mouse_up(e);
            return true;
        }
        return false;
    }
    // Новое нажатие своей кнопки заменяет незавершённый прежний жест.
    cancel_mouse();
    Widget* hit = overlay_ ? overlay_->hit_test(e.x, e.y) : nullptr;
    if (overlay_ && !hit) {
        // Клик мимо оверлея — закрыть его; поглощён или достаётся тому, что под мышью.
        const OutsideClick callback = on_outside_click_;  // колбэк может закрыть оверлей
        if (!callback || callback(e)) return true;
        if (overlay_) return true;  // оверлей не закрыли — клик не пропускаем
    }
    if (!hit) hit = this->hit(e.x, e.y);
    if (Widget* target = focus_target(hit)) set_focus(target);
    for (Widget* w = hit; w; w = w->parent()) {
        if (w->on_mouse_down(e)) {
            // Сам обработчик мог показать оверлей, скрыть или отсоединить виджет.
            if (can_capture(*w)) {
                captured_ = w;
                captured_button_ = e.button;
            } else {
                w->on_mouse_cancel();
            }
            return true;
        }
    }
    return false;
}

void WidgetHost::cancel_mouse() {
    if (Widget* captured = std::exchange(captured_, nullptr)) captured->on_mouse_cancel();
}

void WidgetHost::cancel_mouse(const Widget& subtree) {
    if (captured_ && captured_->is_within(subtree)) cancel_mouse();
}

platform::MouseCursor WidgetHost::mouse_cursor() const {
    const Widget* target = captured_;
    if (!target && pointer_) {
        const auto [x, y] = *pointer_;
        // Оверлей блокирует действие на границе за его пределами.
        target = overlay_ ? overlay_->hit_test(x, y) : hit(x, y);
    }
    return target ? target->mouse_cursor() : platform::MouseCursor::Arrow;
}

void WidgetHost::forget(const Widget& subtree) {
    cancel_mouse(subtree);
    if (focus_ && focus_->is_within(subtree)) focus_ = nullptr;  // без on_focus_changed: виджет уходит
    if (hovered_ && hovered_->is_within(subtree)) hovered_ = nullptr;
    std::erase_if(popups_, [&](const Widget* p) { return p->is_within(subtree); });
    if (overlay_ && overlay_->is_within(subtree)) {
        overlay_ = nullptr;
        on_outside_click_ = nullptr;
    }
    request_redraw();
}

bool WidgetHost::mouse_move(const platform::MouseMoveEvent& e) {
    pointer_ = PointerPosition{e.x, e.y};
    if (captured_ && captured_button_ == platform::MouseButton::Left && e.left_down) {
        captured_->on_mouse_drag(e);
        return true;
    }
    // Наведение: виджет под мышью (оверлей перекрывает остальное; мимо оверлея — то, что
    // под ним: например, полоса меню переключает открытое меню наведением).
    Widget* hit = overlay_ ? overlay_->hit_test(e.x, e.y) : nullptr;
    if (!hit) hit = this->hit(e.x, e.y);
    if (hit != hovered_) {
        if (hovered_) hovered_->on_hover_leave();
        hovered_ = hit;
    }
    if (hovered_) hovered_->on_hover(e);
    return hovered_ != nullptr;
}

void WidgetHost::mouse_leave() {
    pointer_.reset();
    if (Widget* h = std::exchange(hovered_, nullptr)) h->on_hover_leave();
}

bool WidgetHost::wheel(const platform::WheelEvent& e) {
    pointer_ = PointerPosition{e.x, e.y};
    Widget* hit = overlay_ ? overlay_->hit_test(e.x, e.y) : this->hit(e.x, e.y);
    for (Widget* w = hit; w; w = w->parent())
        if (w->on_wheel(e)) return true;
    return false;
}

bool WidgetHost::text(std::string_view text) { return focus_ && focus_->on_text(text); }

bool WidgetHost::text_editing(const platform::TextEditingEvent& e) { return focus_ && focus_->on_text_editing(e); }

void WidgetHost::activity() {
    if (focus_) focus_->on_activity();
}

void WidgetHost::paint(PaintContext& ctx) {
    root_->paint(ctx);
    for (Widget* p : popups_)
        if (p->visible()) p->paint(ctx);
    if (overlay_ && overlay_->visible()) {
        overlay_->paint(ctx);
        return;
    }
    if (!pointer_ || !hovered_ || captured_ || !popups_.empty()) return;
    const auto tip = hovered_->tooltip();
    if (tip.empty() || root_->hit_test(pointer_->x, pointer_->y) != hovered_) return;
    const auto area = root_->bounds();
    const auto& metrics = ctx.measurer.font().metrics();
    const float pad = std::round(metrics.line_height * 0.4F);
    const float max_width = area.w - (4 * pad);
    if (max_width < metrics.cell_width) return;
    const auto label = fit_text(ctx.measurer, std::string(tip), max_width);
    const float width = std::min(area.w, std::ceil(ctx.measurer.layout(label).width) + (2 * pad));
    const float height = std::round(metrics.line_height + pad);
    if (height > area.h) return;
    const float x = std::clamp(pointer_->x, area.x, area.right() - width);
    const float y = std::min(hovered_->bounds().bottom() + 4, area.bottom() - height);
    const float baseline = y + std::round(((height - metrics.ascent - metrics.descent) / 2) + metrics.ascent);
    ctx.renderer.fill_rect({x, y, width, height}, ctx.theme.tab_separator);
    ctx.renderer.fill_rect({x + 1, y + 1, width - 2, height - 2}, ctx.theme.panel_background);
    ctx.renderer.push_clip({x, y, width, height});
    ctx.measurer.draw_text(ctx.glyphs, label, x + pad, baseline, ctx.theme.tab_active_text);
    ctx.renderer.pop_clip();
}

std::uint64_t WidgetHost::revision() const {
    std::uint64_t r = revision_;
    for_each_widget(static_cast<const Widget&>(*root_), [&](const Widget& w) { r += w.content_revision(); });
    if (overlay_) for_each_widget(static_cast<const Widget&>(*overlay_), [&](const Widget& w) { r += w.content_revision(); });
    for (const Widget* p : popups_) for_each_widget(*p, [&](const Widget& w) { r += w.content_revision(); });
    return r;
}

std::optional<Widget::Clock::time_point> WidgetHost::next_tick() const {
    std::optional<Widget::Clock::time_point> best;
    const auto visit = [&](const Widget& w) {
        if (!w.visible()) return;
        if (const auto t = w.next_tick(); t && (!best || *t < *best)) best = t;
    };
    for_each_widget(static_cast<const Widget&>(*root_), visit);
    if (overlay_) for_each_widget(static_cast<const Widget&>(*overlay_), visit);
    for (const Widget* p : popups_) for_each_widget(*p, visit);
    return best;
}

void WidgetHost::tick(Widget::Clock::time_point now) {
    const auto visit = [&](Widget& w) {
        if (const auto t = w.next_tick(); t && *t <= now) w.tick(now);
    };
    for_each_widget(*root_, visit);
    if (overlay_) for_each_widget(*overlay_, visit);
    for (Widget* p : popups_) for_each_widget(*p, visit);
}

}  // namespace b3ed::ui
