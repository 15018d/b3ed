// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Всплывающее окно с текстом у каретки: описание символа от языкового сервера (hover),
// позже — подсказка параметров. Длинные строки переносятся по словам, длинный текст —
// прокручивается колесом. Показывается оверлеем; закрывает владелец (Esc, ввод, щелчок мимо).

#include <cstddef>
#include <string>
#include <vector>

#include "ui/widget.hpp"

namespace b3ed::ui {

class InfoPopup final : public Widget {
public:
    static constexpr float kMaxWidthCells = 80;
    static constexpr std::size_t kMaxVisibleLines = 18;

    explicit InfoPopup(FontMeasurer& measurer) : measurer_(&measurer) { set_visible(false); }

    void set_text(std::string_view text);
    // У якоря (прямоугольник каретки, координаты окна): ниже, если помещается, иначе выше.
    void place(const render::Rect& anchor, const render::Rect& window);
    const std::vector<std::string>& lines() const noexcept { return lines_; }

    void paint(PaintContext& ctx) override;
    bool on_mouse_down(const platform::MouseButtonEvent& /*e*/) override { return true; }
    bool on_wheel(const platform::WheelEvent& e) override;

private:
    float row_height() const;
    void wrap(float max_width);

    FontMeasurer* measurer_;
    std::string text_;
    std::vector<std::string> lines_;
    std::size_t scroll_ = 0;
};

}  // namespace b3ed::ui
