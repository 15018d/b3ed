// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace b3ed::app {

struct GuiOptions {
    std::vector<std::filesystem::path> files;  // открываются вкладками; активна последняя
    // Переопределения настроек из командной строки (слой kCommandLine поверх settings.json).
    std::optional<std::string> font;
    std::optional<double> font_size;
    std::optional<double> text_contrast;
    // Пользовательский settings.json (по умолчанию — в каталоге конфигурации ОС).
    std::optional<std::filesystem::path> settings_file;
    std::optional<std::filesystem::path> screenshot;  // отрисовать кадр в PNG и выйти
    float scroll_lines = 0;  // начальная прокрутка (для скриншотов)
    // Команды, выполняемые до первого кадра ("editor.select_all", "type:текст") —
    // сценарии для скриншотов и эталонных тестов UI.
    std::vector<std::string> exec;
    // Без сессии: ничего не восстанавливать и не запоминать (--no-session; всегда при --screenshot).
    bool no_session = false;
};

int run_gui(const GuiOptions& options);

}  // namespace b3ed::app
