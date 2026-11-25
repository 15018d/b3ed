// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Отступы: определение стиля файла (табы/пробелы, ширина) и вспомогательные функции.

#include <cstddef>
#include <string>
#include <string_view>

#include "core/piece_tree.hpp"
#include "core/text_nav.hpp"

namespace b3ed {

enum class IndentSyntax { None, Cpp, Python, Markdown, Java, Xml };

struct IndentStyle {
    bool use_tabs = false;
    int width = 4;  // ширина отступа в колонках (и ширина таба при отображении)

    // Текст одного уровня отступа.
    std::string unit() const { return use_tabs ? std::string("\t") : std::string(static_cast<std::size_t>(width), ' '); }
    friend bool operator==(const IndentStyle&, const IndentStyle&) = default;
};

// Определить стиль по содержимому (первые max_lines строк): что чаще начинает строки —
// табы или пробелы, и какой шаг между уровнями отступа встречается чаще (2, 4, 8, ...).
// Если данных мало — fallback.
IndentStyle detect_indentation(const TextSnapshot& text, IndentStyle fallback,
                               std::size_t max_lines = 2000);

// Ведущие пробелы и табы строки line.
TextRange leading_whitespace(const TextSnapshot& text, std::size_t line);
// Только префикс до pos: не читает длинный остаток пробельной строки справа.
TextRange leading_whitespace_to(const TextSnapshot& text, std::size_t pos);

// Предыдущая позиция отступа перед pos по визуальным колонкам (табы — до ближайшей
// кратной width). Если перед pos в строке есть не пробел/таб или pos в начале строки,
// возвращает pos. Ширина меньше 1 считается равной 1. Текст не копируется.
std::size_t previous_indent_stop(const TextSnapshot& text, std::size_t pos, int width);

}  // namespace b3ed
