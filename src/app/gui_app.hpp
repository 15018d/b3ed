// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace b3ed::app {

struct GuiOptions {
    std::optional<std::filesystem::path> file;
    std::string font = "monospace";  // запрос fontconfig или путь к файлу шрифта
    float font_size = 15.0F;         // логические пиксели (умножаются на масштаб экрана)
    float text_contrast = 0.35F;     // усиление светлого текста на тёмном фоне (0 — выкл.)
    std::optional<std::filesystem::path> screenshot;  // отрисовать кадр в PNG и выйти
    float scroll_lines = 0;  // начальная прокрутка (для скриншотов)
    // Команды, выполняемые до первого кадра ("editor.select_all", "type:текст") —
    // сценарии для скриншотов и эталонных тестов UI.
    std::vector<std::string> exec;
};

int run_gui(const GuiOptions& options);

}  // namespace b3ed::app
