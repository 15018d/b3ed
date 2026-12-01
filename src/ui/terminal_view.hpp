// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Нижняя панель терминала. Рисует неизменяемую VT-сетку, выделяет и копирует текст;
// любые действия с shell ставит в очередь Session, без PTY-вызовов на UI-потоке.
#include "terminal/session.hpp"
#include "ui/editor_controller.hpp"
#include "ui/widget.hpp"
namespace b3ed::ui {
class TerminalView final : public Widget {
public:
    TerminalView(FontMeasurer& measurer, Clipboard& clipboard);
    void attach(terminal::Session* session);
    void poll();
    bool key(const platform::KeyEvent& event);
    void copy();
    void paste();
    void select_all();
    void scroll(int lines);
    void set_caret_blink(bool enabled) { blink_ = enabled; }
    render::Rect caret_rect() const;
    int rows() const noexcept { return rows_; }
    int columns() const noexcept { return columns_; }
    std::function<void()> on_hide;
    std::function<void()> on_close;
    std::function<void()> on_restart;
    void layout() override;
    void paint(PaintContext& context) override;
    bool focusable() const override { return true; }
    std::uint64_t content_revision() const override { return revision_; }
    bool on_text(std::string_view text) override;
    bool on_text_editing(const platform::TextEditingEvent& event) override;
    bool on_mouse_down(const platform::MouseButtonEvent& event) override;
    void on_mouse_drag(const platform::MouseMoveEvent& event) override;
    void on_mouse_up(const platform::MouseButtonEvent& event) override;
    void on_mouse_cancel() override { dragging_ = false; }
    bool on_wheel(const platform::WheelEvent& event) override;
    void on_focus_changed(bool focused) override;
    void on_activity() override;
    std::optional<Clock::time_point> next_tick() const override;
    void tick(Clock::time_point now) override;

private:
    render::Rect text_area() const;
    std::size_t first_row() const;
    terminal::Position position(float x, float y) const;
    void paint_cells(PaintContext& context);
    void paint_cell(PaintContext& context, const terminal::Cell& cell, render::Rect rectangle,
                    bool selected);
    FontMeasurer* measurer_;
    Clipboard* clipboard_;
    terminal::Session* session_ = nullptr;
    std::shared_ptr<const terminal::Snapshot> snapshot_;
    std::optional<terminal::Position> anchor_;
    std::optional<terminal::Position> head_;
    int rows_ = 1;
    int columns_ = 1;
    std::size_t scrollback_ = 0;
    std::string preedit_;
    std::string input_error_;
    bool dragging_ = false;
    bool blink_ = true;
    bool suppress_text_ = false;
    Clock::time_point blink_start_ = Clock::now();
    std::uint64_t revision_ = 0;
};
}  // namespace b3ed::ui
