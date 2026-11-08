// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Дерево (боковая панель проекта, позже — структура файла, результаты поиска).
// Не знает о файлах: строки даёт владелец (set_rows), действия — колбэки.
// Мышь: щелчок по каталогу — раскрыть/свернуть, по файлу — открыть. Клавиатура —
// команды sidebar.* (перепривязываемые), набор букв — переход к строке на эту букву.

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "ui/widget.hpp"

namespace b3ed::ui {

struct TreeRow {
    int depth = 0;
    std::string label;
    bool expandable = false;
    bool expanded = false;
    bool current = false;  // открыт в активной вкладке — подсвечивается
    friend bool operator==(const TreeRow&, const TreeRow&) = default;
};

class TreeView final : public Widget {
public:
    explicit TreeView(FontMeasurer& measurer) : measurer_(&measurer) {}

    void set_rows(std::vector<TreeRow> rows);
    const std::vector<TreeRow>& rows() const noexcept { return rows_; }
    std::optional<std::size_t> selected() const noexcept { return selected_; }
    void select(std::size_t index);  // и прокрутить к строке
    // Подсказка, когда строк нет ("No folder opened").
    void set_empty_hint(std::vector<std::string> lines);

    // ---- навигация (команды sidebar.*)
    void move_selection(int delta);
    void move_page(int direction);
    void select_edge(bool last);

    std::function<void(std::size_t)> on_toggle;    // раскрыть/свернуть каталог
    std::function<void(std::size_t)> on_activate;  // открыть файл (щелчок, Enter)

    bool focusable() const override { return true; }
    void layout() override;
    void paint(PaintContext& ctx) override;
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    bool on_wheel(const platform::WheelEvent& e) override;
    bool on_text(std::string_view text) override;
    void on_hover(const platform::MouseMoveEvent& e) override;
    void on_hover_leave() override;
    void on_focus_changed(bool /*focused*/) override { request_redraw(); }

private:
    float row_height() const;
    std::size_t page_rows() const;
    void ensure_visible(std::size_t index);
    void clamp_scroll();
    std::optional<std::size_t> row_at(float y) const;

    FontMeasurer* measurer_;
    std::vector<TreeRow> rows_;
    std::vector<std::string> empty_hint_;
    std::optional<std::size_t> selected_;
    std::optional<std::size_t> hover_;
    float scroll_ = 0;  // пиксели
};

// Перетаскиваемая граница между панелями: сообщает положение мыши (x — для вертикальной
// границы между колонками, y — для горизонтальной между строками).
class Splitter final : public Widget {
public:
    std::function<void(float x, float y)> on_drag;

    bool on_mouse_down(const platform::MouseButtonEvent& e) override { return e.button == platform::MouseButton::Left; }
    void on_mouse_drag(const platform::MouseMoveEvent& e) override {
        if (on_drag) on_drag(e.x, e.y);
    }
    void on_hover(const platform::MouseMoveEvent& /*e*/) override;
    void on_hover_leave() override;
    void paint(PaintContext& ctx) override;

private:
    bool hover_ = false;
};

}  // namespace b3ed::ui
