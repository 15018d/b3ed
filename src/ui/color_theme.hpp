// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Цветовые темы — данные: базовая встроенная палитра и строгие переопределения.
// Неизвестные ключи и неверные цвета отклоняют документ целиком.
#include <span>
#include <string>
#include <string_view>

#include "core/result.hpp"
#include "ui/theme.hpp"

namespace b3ed::ui {
struct ColorTheme {
    std::string name;
    EditorTheme colors;
};
std::span<const std::string_view> builtin_color_theme_ids();
bool is_builtin_color_theme(std::string_view id);
std::string_view builtin_color_theme_text(std::string_view id);
const ColorTheme& builtin_color_theme(std::string_view id);
Result<ColorTheme> parse_color_theme(std::string_view text);
}  // namespace b3ed::ui
