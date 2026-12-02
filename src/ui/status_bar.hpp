// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Строка состояния: слева — позиция, справа — свойства файла, посередине — сообщение
// (обрезается с «…», никогда не наезжает на соседей).

#include <functional>
#include <string>
#include <vector>

#include "ui/widget.hpp"

namespace b3ed::ui {

class StatusBar final : public Widget {
public:
    enum class Action { kNone, kLineEnding, kSyntax };
    struct Field {
        std::string text;
        Action action = Action::kNone;
        friend bool operator==(const Field&, const Field&) = default;
    };

    explicit StatusBar(FontMeasurer& measurer) : measurer_(&measurer) {}
    std::function<void(Action)> on_action;
    float preferred_height() const;
    void set(std::string left, std::string message, std::vector<Field> right, bool error);
    void layout() override;
    void paint(PaintContext& ctx) override;
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    void on_mouse_up(const platform::MouseButtonEvent& e) override;
    void on_mouse_cancel() override { pressed_ = Action::kNone; }
    void on_hover(const platform::MouseMoveEvent& e) override;
    void on_hover_leave() override;

private:
    Action action_at(float x, float y) const;
    FontMeasurer* measurer_;
    std::string left_;
    std::string message_;
    std::vector<Field> right_;
    std::vector<render::Rect> right_bounds_;
    float right_start_ = 0;
    Action hovered_ = Action::kNone;
    Action pressed_ = Action::kNone;
    bool error_ = false;
};

// Текст, укороченный до ширины max_width с «…» в конце.
std::string fit_text(FontMeasurer& measurer, const std::string& text, float max_width);

}  // namespace b3ed::ui
