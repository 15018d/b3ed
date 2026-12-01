// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Виджет редактора: EditorController (логика) + EditorView (отрисовка) + поведение
// окна: мышь с автопрокруткой, ввод текста и IME, мигание каретки.

#include <functional>
#include <memory>
#include <string_view>

#include "ui/editor_controller.hpp"
#include "ui/editor_settings.hpp"
#include "ui/editor_view.hpp"
#include "ui/widget.hpp"

namespace b3ed::ui {

struct EditorWidgetOptions {
    EditorViewOptions view = {};
    bool caret_blink = true;
};

class EditorWidget final : public Widget {
public:
    EditorWidget(std::shared_ptr<Document> doc, FontMeasurer& measurer, Clipboard& clipboard, render::GlyphCache& glyphs,
                 const EditorOptions& options, EditorWidgetOptions widget_options = {});

    EditorController& controller() noexcept { return controller_; }
    const EditorController& controller() const noexcept { return controller_; }
    EditorView& view() noexcept { return view_; }
    void set_caret_blink(bool blink) { widget_options_.caret_blink = blink; restart_blink(); }
    void apply_settings(const config::Settings& settings, std::string_view language);

    // Двойной щелчок (после выделения слова): например, переход к результату поиска.
    std::function<void()> on_double_click;

    // Прямоугольник каретки в координатах окна (для окна кандидатов IME).
    render::Rect caret_rect();

    void layout() override;
    void paint(PaintContext& ctx) override;
    bool focusable() const override { return true; }
    // Новый разбор подсветки без правки текста — тоже повод перерисовать.
    std::uint64_t content_revision() const override {
        return controller_.revision() + view_.revision() + (view_.styler() ? view_.styler()->revision() : 0);
    }
    std::optional<Clock::time_point> next_tick() const override;
    void tick(Clock::time_point now) override;

    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    void on_mouse_drag(const platform::MouseMoveEvent& e) override;
    void on_mouse_up(const platform::MouseButtonEvent& e) override;
    void on_mouse_cancel() override;
    bool on_wheel(const platform::WheelEvent& e) override;
    bool on_text(std::string_view text) override;
    bool on_text_editing(const platform::TextEditingEvent& e) override;
    void on_focus_changed(bool focused) override;
    void on_activity() override { restart_blink(); }

private:
    void restart_blink();
    bool caret_visible(Clock::time_point now) const;

    ViewMeasurer measurer_;  // ширина таба этого вида; до контроллера и вида — они его держат
    EditorController controller_;
    EditorView view_;
    EditorWidgetOptions widget_options_;
    EditorSettings settings_;
    Clock::time_point blink_start_ = Clock::now();
    bool autoscrolling_ = false;
    std::pair<float, float> drag_point_{0, 0};  // координаты области текста
    Clock::time_point last_autoscroll_;
};

}  // namespace b3ed::ui
