// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/editor_widget.hpp"

#include <utility>

namespace b3ed::ui {
namespace {

using namespace std::chrono_literals;
constexpr auto kBlinkInterval = 530ms;
constexpr auto kBlinkStopAfter = 30s;  // дальше каретка горит постоянно — процессор спит
constexpr auto kAutoscrollTick = 16ms;

}  // namespace

EditorWidget::EditorWidget(std::shared_ptr<Document> doc, FontMeasurer& measurer, Clipboard& clipboard,
                           render::GlyphCache& glyphs, const EditorOptions& options, EditorWidgetOptions widget_options)
    : measurer_(measurer, options.indent.width),
      controller_(std::move(doc), measurer_, clipboard, options),
      view_(controller_, measurer_, glyphs, widget_options.view),
      widget_options_(widget_options) {}

void EditorWidget::layout() { view_.set_bounds(bounds()); }

void EditorWidget::apply_settings(const config::Settings& settings, std::string_view language) {
    auto options = controller_.options();
    if (settings_.apply(options, controller_.document().text(), settings, language))
        controller_.set_options(options);
}

render::Rect EditorWidget::caret_rect() {
    const auto c = controller_.primary_caret_rect();
    const render::Rect area = view_.text_area();
    return {area.x + c.x, area.y + c.y, c.w, c.h};
}

void EditorWidget::restart_blink() {
    blink_start_ = Clock::now();
    request_redraw();
}

bool EditorWidget::caret_visible(Clock::time_point now) const {
    if (!focused()) return false;
    if (!widget_options_.caret_blink || now - blink_start_ >= kBlinkStopAfter) return true;
    return ((now - blink_start_) / kBlinkInterval) % 2 == 0;
}

void EditorWidget::paint(PaintContext& ctx) { view_.paint(ctx.renderer, caret_visible(ctx.now)); }

std::optional<Widget::Clock::time_point> EditorWidget::next_tick() const {
    if (autoscrolling_) return last_autoscroll_ + kAutoscrollTick;
    if (!focused() || !widget_options_.caret_blink) return std::nullopt;
    const auto now = Clock::now();
    if (now - blink_start_ >= kBlinkStopAfter) return std::nullopt;  // мигание закончилось — спим
    return blink_start_ + (((now - blink_start_) / kBlinkInterval) + 1) * kBlinkInterval;
}

void EditorWidget::tick(Clock::time_point now) {
    if (autoscrolling_ && now - last_autoscroll_ >= kAutoscrollTick) {
        const float dt = std::chrono::duration<float>(now - last_autoscroll_).count();
        last_autoscroll_ = now;
        autoscrolling_ = controller_.drag_autoscroll(drag_point_.first, drag_point_.second, dt);
    }
    request_redraw();  // фаза мигания сменилась
}

bool EditorWidget::on_mouse_down(const platform::MouseButtonEvent& e) {
    const auto [x, y] = view_.to_text(e.x, e.y);
    if (e.button == platform::MouseButton::Middle) {
        // X11/Wayland: средняя кнопка вставляет «первичное выделение» в точку клика.
        const std::string text = controller_.clipboard().primary_text();
        if (!text.empty()) {
            controller_.mouse_down(x, y, 1, platform::kModNone);
            controller_.mouse_up();
            controller_.insert(text);
        }
        return false;
    }
    if (e.button != platform::MouseButton::Left) return false;
    controller_.mouse_down(x, y, e.clicks, e.mods);
    restart_blink();
    if (e.clicks == 2 && on_double_click) on_double_click();
    return true;  // захватить мышь: протягивание придёт сюда же
}

void EditorWidget::on_mouse_drag(const platform::MouseMoveEvent& e) {
    const auto [x, y] = view_.to_text(e.x, e.y);
    drag_point_ = {x, y};
    controller_.mouse_drag(x, y);
    const render::Rect area = view_.text_area();
    const bool outside = x < 0 || y < 0 || x > area.w || y > area.h;
    if (outside && !autoscrolling_) last_autoscroll_ = Clock::now();
    autoscrolling_ = outside;
}

void EditorWidget::on_mouse_up(const platform::MouseButtonEvent& /*e*/) {
    on_mouse_cancel();
}

void EditorWidget::on_mouse_cancel() {
    controller_.mouse_up();
    autoscrolling_ = false;
}

bool EditorWidget::on_wheel(const platform::WheelEvent& e) {
    const float step = 3 * controller_.measurer().line_height();  // 3 строки за щелчок колеса
    if ((e.mods & platform::kModShift) != 0) {  // Shift+колесо — горизонтальная прокрутка
        controller_.scroll_by(-e.dy * step, 0);
    } else {
        controller_.scroll_by(-e.dx * step, -e.dy * step);
    }
    return true;
}

bool EditorWidget::on_text(std::string_view text) {
    controller_.type(text);
    restart_blink();
    return true;
}

bool EditorWidget::on_text_editing(const platform::TextEditingEvent& e) {
    controller_.set_preedit(e.text, e.cursor);
    return true;
}

void EditorWidget::on_focus_changed(bool focused) {
    if (focused) restart_blink();
    // Потеря фокуса отменяет незавершённую композицию; SDL не на всех backend
    // присылает пустой preedit. Иначе он продолжит блокировать автосохранение.
    else if (!controller_.preedit().empty()) controller_.set_preedit({}, 0);
    request_redraw();
}

}  // namespace b3ed::ui
