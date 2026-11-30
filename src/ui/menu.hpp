// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Главное меню — данные, как кеймап: встроенный default_menu.json + пользовательский
// menu.json (пункты дописываются в меню с тем же "id", новые "id" — новые меню).
//
//   [ { "caption": "File", "id": "file", "children": [
//         { "command": "app.new_file" },                      // заголовок — из реестра команд
//         { "caption": "-" },                                 // разделитель
//         { "caption": "Auto Save", "command": "app.toggle_auto_save",
//           "checkbox": [{ "key": "setting.auto_save", "operator": "not_equal", "operand": "off" }] },
//     ] } ]
//
// Сочетание клавиш у пункта — из текущего кеймапа; галочка — те же условия, что "context"
// в keybindings.json. Виджеты: MenuBar (полоса заголовков) и MenuPopup (выпадающий список).

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "commands/command_registry.hpp"
#include "config/settings.hpp"
#include "core/json.hpp"
#include "ui/keymap.hpp"
#include "ui/widget.hpp"

namespace b3ed::ui {

// NOLINTBEGIN(readability-redundant-member-init): явные «= {}» нужны GCC для designated init
struct MenuItem {
    std::string id = {};       // у меню верхнего уровня: "file", "edit"...
    std::string caption = {};  // пусто — заголовок команды
    std::string command = {};
    json::Object args = {};
    std::vector<ContextCondition> checkbox = {};  // непусто — пункт с галочкой
    bool is_checkbox = false;
    bool separator = false;
    std::vector<MenuItem> children = {};  // у меню верхнего уровня
};
// NOLINTEND(readability-redundant-member-init)

// Дописать меню из JSON в menus. Ошибка синтаксиса — Status с ошибкой (menus не меняется);
// проблемы отдельных пунктов (неизвестная команда, ключ контекста) — в diagnostics.
Status load_menu_json(std::string_view text, std::string_view source, const commands::CommandRegistry* registry,
                      const ContextProvider* contexts, std::vector<MenuItem>& menus, std::vector<std::string>& diagnostics);
std::string_view default_menu_text() noexcept;
// Индексы видимых заголовков. Полный каталог сохраняется для Alt+клавиша и app.open_menu.
std::vector<std::size_t> menu_bar_indices(const std::vector<MenuItem>& menus, const config::Settings& settings);

// Строка выпадающего меню, готовая к показу.
struct MenuRow {
    std::string caption;
    std::string shortcut;  // "Ctrl+S"
    bool separator = false;
    bool checkbox = false;
    bool checked = false;
    friend bool operator==(const MenuRow&, const MenuRow&) = default;
};

// Полоса заголовков меню.
class MenuBar final : public Widget {
public:
    explicit MenuBar(FontMeasurer& measurer) : measurer_(&measurer) {}

    void set_captions(std::vector<std::string> captions);
    void set_open(std::optional<std::size_t> index);  // подсветить открытое меню
    float preferred_height() const;
    // Прямоугольник заголовка (для размещения выпадающего списка под ним).
    render::Rect caption_rect(std::size_t index) const;
    std::optional<std::size_t> caption_at(float x, float y) const;

    std::function<void(std::size_t)> on_click;  // нажатие на заголовок
    std::function<void(std::size_t)> on_caption_hover;  // наведение (переключить открытое меню)

    void layout() override;
    void paint(PaintContext& ctx) override;
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    void on_hover(const platform::MouseMoveEvent& e) override;
    void on_hover_leave() override;

private:
    FontMeasurer* measurer_;
    std::vector<std::string> captions_;
    std::vector<float> x_;  // левые края заголовков (от bounds().x)
    std::optional<std::size_t> open_;
    std::optional<std::size_t> hover_;
};

// Выпадающий список пунктов одного меню (оверлей).
class MenuPopup final : public Widget {
public:
    explicit MenuPopup(FontMeasurer& measurer) : measurer_(&measurer) { set_visible(false); }

    void set_rows(std::vector<MenuRow> rows);
    // Разместить под заголовком (anchor), не выходя за окно.
    void place(const render::Rect& anchor, const render::Rect& window);

    std::optional<std::size_t> selected() const noexcept { return selected_; }
    void move_selection(int delta);  // разделители пропускаются, по кругу
    void select_first();

    // Щелчок по пункту — владелец выполнит его (позже, вне обработки мыши).
    std::function<void(std::size_t)> on_activate;

    void paint(PaintContext& ctx) override;
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    void on_hover(const platform::MouseMoveEvent& e) override;
    std::uint64_t content_revision() const override { return revision_; }

private:
    float row_height(const MenuRow& r) const;
    std::optional<std::size_t> row_at(float y) const;

    FontMeasurer* measurer_;
    std::vector<MenuRow> rows_;
    std::optional<std::size_t> selected_;
    std::uint64_t revision_ = 1;
};

}  // namespace b3ed::ui
