// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Цвета интерфейса. Встроенные и пользовательские JSON-темы — ui/color_theme.

#include <array>

#include "core/text_style.hpp"
#include "terminal/model.hpp"
#include "render/renderer.hpp"

namespace b3ed::ui {

struct EditorTheme {
    render::Color background = render::Color::rgb(0x1E1F22);
    render::Color gutter_background = render::Color::rgb(0x1E1F22);
    render::Color line_number = render::Color::rgb(0x4B5059);
    render::Color line_number_current = render::Color::rgb(0xA1A3AB);
    render::Color text = render::Color::rgb(0xBCBEC4);
    render::Color whitespace = render::Color::rgb(0x6F737A);
    render::Color current_line = render::Color::rgb(0x26282E);
    render::Color selection = render::Color::rgb(0x214283);
    render::Color find_match = render::Color::rgb(0x52472A);  // все совпадения поиска (текущее — выделение)
    // Подсветка синтаксиса: цвет каждого стиля (порядок — enum Style; kDefault — цвет text).
    std::array<render::Color, kStyleCount> syntax = {
        render::Color::rgb(0xBCBEC4),  // default
        render::Color::rgb(0x7A7E85),  // comment
        render::Color::rgb(0xCF8E6D),  // keyword
        render::Color::rgb(0x6AAB73),  // string
        render::Color::rgb(0xCF8E6D),  // string.escape
        render::Color::rgb(0x2AACB8),  // number
        render::Color::rgb(0xC77DBB),  // constant
        render::Color::rgb(0xCF8E6D),  // constant.builtin (true, nullptr)
        render::Color::rgb(0x16BAAC),  // type
        render::Color::rgb(0xCF8E6D),  // type.builtin (int, char)
        render::Color::rgb(0x56A8F5),  // function
        render::Color::rgb(0x56A8F5),  // function.builtin
        render::Color::rgb(0xB3AE60),  // function.macro
        render::Color::rgb(0xBCBEC4),  // variable
        render::Color::rgb(0xCF8E6D),  // variable.builtin (this, self)
        render::Color::rgb(0xBCBEC4),  // variable.parameter
        render::Color::rgb(0xC77DBB),  // property
        render::Color::rgb(0xB3AE60),  // attribute
        render::Color::rgb(0xD5B778),  // tag
        render::Color::rgb(0x7A7E85),  // label
        render::Color::rgb(0x16BAAC),  // module
        render::Color::rgb(0xBCBEC4),  // operator
        render::Color::rgb(0xA1A3AB),  // punctuation
        render::Color::rgb(0xBCBEC4),  // embedded
    };
    render::Color caret = render::Color::rgb(0xCED0D6);
    render::Color preedit_background = render::Color::rgb(0x2B2D30);
    render::Color preedit_underline = render::Color::rgb(0xCED0D6);
    render::Color status_background = render::Color::rgb(0x2B2D30);
    render::Color status_text = render::Color::rgb(0x8C8F94);
    render::Color status_error = render::Color::rgb(0xE06C75);
    // Панели и оверлеи (палитра команд, позже — диалоги, быстрое открытие)
    render::Color panel_background = render::Color::rgb(0x2B2D30);
    render::Color panel_border = render::Color::rgb(0x43454A);
    render::Color panel_input_background = render::Color::rgb(0x1E1F22);
    render::Color list_selected = render::Color::rgb(0x2E436E);
    render::Color list_match = render::Color::rgb(0x548AF7);  // совпавшие символы нечёткого поиска
    render::Color dim_text = render::Color::rgb(0x6F737A);     // подсказки, сочетания клавиш
    // Вкладки
    render::Color tab_bar_background = render::Color::rgb(0x2B2D30);
    render::Color tab_active_background = render::Color::rgb(0x1E1F22);  // = фон редактора: вкладка «сливается» с ним
    render::Color tab_hover_background = render::Color::rgb(0x323438);
    render::Color tab_text = render::Color::rgb(0x8C8F94);
    render::Color tab_active_text = render::Color::rgb(0xDFE1E5);
    render::Color tab_accent = render::Color::rgb(0x548AF7);  // полоска активной вкладки в группе с фокусом
    render::Color tab_separator = render::Color::rgb(0x393B40);
    // Диагностика языкового сервера: подчёркивания и счётчики
    render::Color diag_error = render::Color::rgb(0xF75464);
    render::Color diag_warning = render::Color::rgb(0xE0B060);
    render::Color diag_info = render::Color::rgb(0x548AF7);
    render::Color diag_hint = render::Color::rgb(0x6F737A);
    // Изменения относительно git: полоски в гаттере и имена в дереве
    render::Color diff_added = render::Color::rgb(0x549159);
    render::Color diff_modified = render::Color::rgb(0x375FAD);
    render::Color diff_deleted = render::Color::rgb(0xC94F4F);
    render::Color git_modified = render::Color::rgb(0x6CA6E0);
    render::Color git_added = render::Color::rgb(0x73BD79);
    render::Color git_ignored = render::Color::rgb(0x6F737A);
    render::Color git_conflict = render::Color::rgb(0xE06C75);
    // Боковая панель
    render::Color sidebar_background = render::Color::rgb(0x2B2D30);
    render::Color sidebar_text = render::Color::rgb(0xBCBEC4);
    render::Color sidebar_selected_inactive = render::Color::rgb(0x393B40);  // выделение без фокуса
    // Цветовые роли значков дерева: независимы от статуса git у подписи.
    render::Color icon_file = render::Color::rgb(0x8C8F94);
    render::Color icon_folder = render::Color::rgb(0xD5B778);
    render::Color icon_source = render::Color::rgb(0x56A8F5);
    render::Color icon_config = render::Color::rgb(0xB3AE60);
    render::Color icon_document = render::Color::rgb(0xA1A3AB);
    render::Color icon_image = render::Color::rgb(0x6AAB73);
    render::Color icon_archive = render::Color::rgb(0xC77DBB);
    render::Color icon_binary = render::Color::rgb(0x7A7E85);
    terminal::Palette terminal;
};

}  // namespace b3ed::ui
