// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Список автодополнения у каретки: вид элемента (fn, var...), подпись с подсвеченными
// совпавшими символами, деталь (тип, сигнатура) — приглушённо справа. Без поля ввода и
// без фокуса: фильтрует владелец по набранному в редакторе, клавиши — команды completion.*.

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "core/fuzzy.hpp"
#include "ui/widget.hpp"

namespace b3ed::ui {

struct CompletionRow {
    std::string kind;
    std::string label;
    std::string detail;
    FuzzyMatch match = {};  // NOLINT(readability-redundant-member-init): GCC, designated init
};

class CompletionPopup final : public Widget {
public:
    static constexpr std::size_t kMaxVisible = 10;
    static constexpr float kMaxWidthCells = 72;

    explicit CompletionPopup(FontMeasurer& measurer) : measurer_(&measurer) { set_visible(false); }

    void set_rows(std::vector<CompletionRow> rows);  // выбор — на первом
    const std::vector<CompletionRow>& rows() const noexcept { return rows_; }
    std::size_t selected() const noexcept { return selected_; }
    void move_selection(int delta);  // по кругу
    void move_page(int direction);
    // Под якорем (начало слова в строке каретки, координаты окна); не помещается — над ним.
    void place(const render::Rect& anchor, const render::Rect& window);

    std::function<void(std::size_t)> on_click;  // выбрать и принять (владелец — позже, вне мыши)

    void paint(PaintContext& ctx) override;
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    bool on_wheel(const platform::WheelEvent& e) override;
    std::uint64_t content_revision() const override { return revision_; }

private:
    float row_height() const;
    void ensure_visible();

    FontMeasurer* measurer_;
    std::vector<CompletionRow> rows_;
    std::size_t selected_ = 0;
    std::size_t scroll_ = 0;
    std::uint64_t revision_ = 1;
};

}  // namespace b3ed::ui
