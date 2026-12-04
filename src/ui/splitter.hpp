// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
#include "ui/widget.hpp"

namespace b3ed::ui {

// Перетаскиваемая граница между панелями: сообщает положение мыши (x — для вертикальной
// границы между колонками, y — для горизонтальной между строками).
class Splitter final : public Widget {
public:
    enum class Direction : std::uint8_t { Columns, Rows };
    explicit Splitter(Direction direction = Direction::Columns) : direction_(direction) {}
    void set_direction(Direction direction) { direction_ = direction; }
    platform::MouseCursor mouse_cursor() const override {
        return direction_ == Direction::Columns ? platform::MouseCursor::ResizeHorizontal
                                                : platform::MouseCursor::ResizeVertical;
    }
    std::function<void(float x, float y)> on_drag;

    bool on_mouse_down(const platform::MouseButtonEvent& e) override { return e.button == platform::MouseButton::Left; }
    void on_mouse_drag(const platform::MouseMoveEvent& e) override {
        if (on_drag) on_drag(e.x, e.y);
    }
    void on_hover(const platform::MouseMoveEvent& /*e*/) override;
    void on_hover_leave() override;
    void paint(PaintContext& ctx) override;

private:
    Direction direction_;
    bool hover_ = false;
};

}  // namespace b3ed::ui
