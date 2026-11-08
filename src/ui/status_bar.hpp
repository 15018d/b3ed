// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Строка состояния: слева — позиция, справа — свойства файла, посередине — сообщение
// (обрезается с «…», никогда не наезжает на соседей).

#include <string>

#include "ui/widget.hpp"

namespace b3ed::ui {

class StatusBar final : public Widget {
public:
    void set(std::string left, std::string message, std::string right, bool error);
    void paint(PaintContext& ctx) override;

private:
    std::string left_;
    std::string message_;
    std::string right_;
    bool error_ = false;
};

// Текст, укороченный до ширины max_width с «…» в конце.
std::string fit_text(FontMeasurer& measurer, const std::string& text, float max_width);

}  // namespace b3ed::ui
