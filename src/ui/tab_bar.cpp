// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/tab_bar.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "ui/status_bar.hpp"

namespace b3ed::ui {
namespace {

constexpr float kMinTabCells = 8;
constexpr float kMaxTabCells = 32;
constexpr std::string_view kClose = "×";
constexpr std::string_view kModified = "●";
// Отступы в ширинах ячейки: слева от текста, между текстом и кнопкой, справа от кнопки.
constexpr float kPadLeft = 1.2F;
constexpr float kGap = 0.6F;
constexpr float kPadRight = 0.6F;
constexpr float kDragThresholdCells = 0.6F;  // дальше — перетаскивание (щелчок с дрожанием руки — нет)

}  // namespace

float TabBar::preferred_height() const { return std::round(measurer_->line_height() * 1.7F); }

float TabBar::close_size() const { return std::round(measurer_->line_height() * 1.0F); }

void TabBar::set_tabs(std::vector<TabInfo> tabs, std::size_t active) {
    if (tabs == tabs_ && active == active_) return;
    // Состав списка изменился: сохранённый индекс больше не определяет ту же вкладку.
    if (tabs.size() != tabs_.size()) cancel_drag();
    const bool active_changed = active != active_ || tabs.size() != tabs_.size();
    if (active_changed || (hover_ && *hover_ < tabs.size() && tabs[*hover_].path != tabs_[*hover_].path))
        on_hover_leave();
    tabs_ = std::move(tabs);
    active_ = tabs_.empty() ? 0 : std::min(active, tabs_.size() - 1);
    if (hover_ && *hover_ >= tabs_.size()) hover_.reset();
    measure();
    if (active_changed) ensure_active_visible();
    request_redraw();
}

void TabBar::set_focused_group(bool focused) {
    if (focused == focused_group_) return;
    focused_group_ = focused;
    request_redraw();
}

void TabBar::measure() {
    const float cell = measurer_->cell_width();
    slots_.clear();
    float x = 0;
    for (const TabInfo& t : tabs_) {
        float w = (cell * (kPadLeft + kGap + kPadRight)) + measurer_->layout(t.title).width + close_size();
        if (!t.detail.empty()) w += cell + measurer_->layout(t.detail).width;
        w = std::round(std::clamp(w, cell * kMinTabCells, cell * kMaxTabCells));
        slots_.push_back({x, w});
        x += w;
    }
}

void TabBar::layout() {
    measure();
    // Окно стало шире — прокрутка могла стать лишней.
    scroll_ = std::clamp(scroll_, 0.0F, std::max(0.0F, content_width() - bounds().w));
    ensure_active_visible();
}

void TabBar::ensure_active_visible() {
    if (active_ >= slots_.size() || bounds().w <= 0) return;
    const Slot& s = slots_[active_];
    scroll_ = std::min(scroll_, s.x);
    if (s.x + s.w > scroll_ + bounds().w) scroll_ = s.x + s.w - bounds().w;
    scroll_ = std::max(0.0F, scroll_);
}

render::Rect TabBar::tab_rect(std::size_t i) const {
    const render::Rect& b = bounds();
    return {b.x + slots_[i].x - scroll_, b.y, slots_[i].w, b.h};
}

render::Rect TabBar::close_rect(std::size_t i) const {
    const render::Rect t = tab_rect(i);
    const float size = close_size();
    const float pad = std::round(measurer_->cell_width() * kPadRight);
    return {t.right() - pad - size, t.y + std::round((t.h - size) / 2), size, size};
}

std::optional<std::size_t> TabBar::tab_at(float x, float y) const {
    if (!contains(x, y)) return std::nullopt;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const render::Rect r = tab_rect(i);
        if (x >= r.x && x < r.right()) return i;
    }
    return std::nullopt;
}

bool TabBar::over_close_button(std::size_t tab, float x, float y) const {
    if (tab >= slots_.size()) return false;
    const render::Rect r = close_rect(tab);
    return x >= r.x && x < r.right() && y >= r.y && y < r.bottom();
}

bool TabBar::on_mouse_down(const platform::MouseButtonEvent& e) {
    const auto tab = tab_at(e.x, e.y);
    tip_due_.reset();
    tip_visible_ = false;
    request_redraw();
    if (!tab) {
        if (e.button == platform::MouseButton::Left && e.clicks == 2 && on_new) on_new();
        return true;
    }
    if (e.button == platform::MouseButton::Middle ||
        (e.button == platform::MouseButton::Left && over_close_button(*tab, e.x, e.y))) {
        if (on_close) on_close(*tab);
    } else if (e.button == platform::MouseButton::Left) {
        if (on_select) on_select(*tab);
        drag_ = Drag{.tab = *tab, .x = e.x, .y = e.y, .active = false};
    }
    return true;
}

void TabBar::on_mouse_drag(const platform::MouseMoveEvent& e) {
    if (!drag_ || drag_->tab >= tabs_.size()) return;
    if (!drag_->active) {
        const float threshold = measurer_->cell_width() * kDragThresholdCells;
        if (std::abs(e.x - drag_->x) < threshold && std::abs(e.y - drag_->y) < threshold) return;
        drag_->active = true;
        hover_.reset();
        request_redraw();
    }
    if (on_drag) on_drag(drag_->tab, e.x, e.y);
}

bool TabBar::cancel_drag() {
    if (!drag_) return false;
    const bool active = drag_->active;
    drag_.reset();
    request_redraw();
    if (active && on_drag_cancel) on_drag_cancel();
    return true;
}

void TabBar::on_mouse_up(const platform::MouseButtonEvent& e) {
    const std::optional<Drag> drag = std::exchange(drag_, std::nullopt);
    if (drag && drag->active && drag->tab < tabs_.size() && on_drop) on_drop(drag->tab, e.x, e.y);
}

std::size_t TabBar::insertion_index(float x) const {
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const render::Rect r = tab_rect(i);
        if (x < r.x + (r.w / 2)) return i;
    }
    return slots_.size();
}

render::Rect TabBar::insertion_marker(std::size_t index) const {
    const render::Rect& b = bounds();
    const float w = std::max(2.0F, std::round(measurer_->cell_width() * 0.25F));
    float x = b.x;
    if (!slots_.empty()) x = index < slots_.size() ? tab_rect(index).x : tab_rect(slots_.size() - 1).right();
    x = std::clamp(x - (w / 2), b.x, std::max(b.x, b.right() - w));
    return {x, b.y, w, b.h};
}

bool TabBar::on_wheel(const platform::WheelEvent& e) {
    const float overflow = content_width() - bounds().w;
    if (overflow <= 0) return true;
    on_hover_leave();
    const float step = measurer_->cell_width() * 6;
    scroll_ = std::clamp(scroll_ - ((e.dy + e.dx) * step), 0.0F, overflow);
    request_redraw();
    return true;
}

void TabBar::on_hover(const platform::MouseMoveEvent& e) {
    const auto tab = tab_at(e.x, e.y);
    const bool close = tab && over_close_button(*tab, e.x, e.y);
    if (tab == hover_ && close == hover_close_) return;
    hover_ = tab;
    hover_close_ = close;
    tip_visible_ = false;
    tip_due_.reset();
    if (hover_ && !hover_close_ && !tabs_[*hover_].path.empty())
        tip_due_ = Clock::now() + std::chrono::milliseconds(500);
    request_redraw();
}

void TabBar::on_hover_leave() {
    if (!hover_) return;
    hover_.reset();
    hover_close_ = false;
    tip_due_.reset();
    tip_visible_ = false;
    request_redraw();
}

void TabBar::tick(Clock::time_point now) {
    if (!tip_due_ || now < *tip_due_) return;
    tip_due_.reset();
    tip_visible_ = true;
    request_redraw();
}

std::string_view TabBar::tooltip() const {
    return tip_visible_ && hover_ ? std::string_view(tabs_[*hover_].path) : std::string_view{};
}

void TabBar::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    const EditorTheme& th = ctx.theme;
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float line = std::max(1.0F, std::round(m.cell_width * 0.15F));
    const float baseline = b.y + std::round(((b.h - (m.ascent + m.descent)) / 2) + m.ascent);

    ctx.renderer.fill_rect(b, th.tab_bar_background);
    ctx.renderer.push_clip(b);
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        const render::Rect r = tab_rect(i);
        if (r.right() < b.x || r.x > b.right()) continue;
        const TabInfo& t = tabs_[i];
        const bool active = i == active_;
        const bool hovered = hover_ == i;
        if (active) {
            ctx.renderer.fill_rect(r, th.tab_active_background);
            if (focused_group_) ctx.renderer.fill_rect({r.x, r.y, r.w, line * 2}, th.tab_accent);
        } else if (hovered) {
            ctx.renderer.fill_rect(r, th.tab_hover_background);
        }
        ctx.renderer.fill_rect({r.right() - line, r.y + std::round(r.h / 3), line, std::round(r.h / 3)},
                               th.tab_separator);

        // Заголовок (+ уточнение), обрезанный до места перед кнопкой закрытия.
        const render::Rect close = close_rect(i);
        const float text_x = r.x + std::round(m.cell_width * kPadLeft);
        const float avail = close.x - (m.cell_width * kGap) - text_x;
        const float detail_width = t.detail.empty()
                                       ? 0
                                       : std::min(measurer_->layout(t.detail).width + m.cell_width, avail * 0.44F);
        const std::string title = fit_text(*measurer_, t.title, avail - detail_width);
        const auto& color = active ? th.tab_active_text : th.tab_text;
        measurer_->draw_text(ctx.glyphs, title, text_x, baseline, color);
        if (!t.detail.empty()) {
            const float title_w = measurer_->layout(title).width;
            const float detail_avail = avail - title_w - m.cell_width;
            if (detail_avail >= m.cell_width * 0.5F)
                measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, t.detail, detail_avail), text_x + title_w + m.cell_width,
                                     baseline, th.status_text);
        }

        // Кнопка: × — у активной и под мышью; ● — изменённый файл (× поверх при наведении).
        const bool show_close = active || hovered;
        if (hovered && hover_close_) ctx.renderer.fill_rect(close, th.tab_separator);
        std::string_view glyph;
        if (t.modified && !(hovered && hover_close_)) {
            glyph = kModified;
        } else if (show_close) {
            glyph = kClose;
        }
        if (!glyph.empty()) {
            const std::string g(glyph);
            const float gw = measurer_->layout(g).width;
            measurer_->draw_text(ctx.glyphs, g, close.x + std::round((close.w - gw) / 2), baseline, color);
        }
    }
    ctx.renderer.pop_clip();
}

}  // namespace b3ed::ui
