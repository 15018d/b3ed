// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Дерево (боковая панель проекта, позже — структура файла, результаты поиска).
// Не знает о файлах: строки даёт владелец (set_rows), действия — колбэки.
// Мышь: щелчок по каталогу — раскрыть/свернуть, по файлу — открыть (при отпускании: нажали
// и потянули — это перетаскивание строки, владелец решает, куда её можно бросить); правая
// кнопка — контекстное меню. Клавиатура — команды sidebar.* (перепривязываемые), набор
// букв — переход к строке на эту букву.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "ui/widget.hpp"
#include "ui/file_icon_painter.hpp"

namespace b3ed::ui {

// Пометка строки (статус git): цвет имени.
enum class TreeDecoration : std::uint8_t { kNone, kModified, kAdded, kIgnored, kConflict };

struct TreeRow {
    int depth = 0;
    std::string label;
    bool expandable = false;
    bool expanded = false;
    bool current = false;  // открыт в активной вкладке — подсвечивается
    bool contains_current = false;  // активный файл внутри свёрнутого каталога
    TreeDecoration decoration = TreeDecoration::kNone;
    std::optional<FileIcon> icon = std::nullopt;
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
    std::function<void(std::size_t row, float x, float y)> on_context_menu;  // правая кнопка
    // Перетаскивание строки (координаты окна): on_drag — при движении, on_drop — при отпускании.
    std::function<void(std::size_t row, float x, float y)> on_drag;
    std::function<void(std::size_t row, float x, float y)> on_drop;

    // Прямоугольник строки в координатах окна (контекстное меню с клавиатуры).
    render::Rect row_rect(std::size_t row) const;
    // Строка под точкой окна (nullopt — мимо строк).
    std::optional<std::size_t> row_at_point(float x, float y) const;
    // Подсветить строку-цель перетаскивания (каталог, куда переместится строка).
    void set_drop_target(std::optional<std::size_t> row);

    bool focusable() const override { return true; }
    void layout() override;
    void paint(PaintContext& ctx) override;
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    void on_mouse_drag(const platform::MouseMoveEvent& e) override;
    void on_mouse_up(const platform::MouseButtonEvent& e) override;
    void on_mouse_cancel() override {
        press_.reset();
        set_drop_target(std::nullopt);
    }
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
    bool has_icons_ = false;
    FileIconPainter icon_painter_;
    std::vector<std::string> empty_hint_;
    std::optional<std::size_t> selected_;
    std::optional<std::size_t> hover_;
    std::optional<std::size_t> drop_target_;
    float scroll_ = 0;  // пиксели
    struct Press {
        std::size_t row = 0;
        float x = 0;
        float y = 0;
        bool dragging = false;
    };
    std::optional<Press> press_;  // левая кнопка нажата на строке
};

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
