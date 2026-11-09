// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Цвета интерфейса. TODO(фаза 4): загрузка тем из JSON, светлая тема.

#include "render/renderer.hpp"

namespace b3ed::ui {

struct EditorTheme {
    render::Color background = render::Color::rgb(0x1E1F22);
    render::Color gutter_background = render::Color::rgb(0x1E1F22);
    render::Color line_number = render::Color::rgb(0x4B5059);
    render::Color line_number_current = render::Color::rgb(0xA1A3AB);
    render::Color text = render::Color::rgb(0xBCBEC4);
    render::Color current_line = render::Color::rgb(0x26282E);
    render::Color selection = render::Color::rgb(0x214283);
    render::Color find_match = render::Color::rgb(0x52472A);  // все совпадения поиска (текущее — выделение)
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
    // Боковая панель
    render::Color sidebar_background = render::Color::rgb(0x2B2D30);
    render::Color sidebar_text = render::Color::rgb(0xBCBEC4);
    render::Color sidebar_selected_inactive = render::Color::rgb(0x393B40);  // выделение без фокуса
};

}  // namespace b3ed::ui
