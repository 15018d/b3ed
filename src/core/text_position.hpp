// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Позиции в тексте.
//
// Внутри редактора позиция — байтовое смещение (offset) или пара (line, column),
// где column — тоже в байтах UTF-8 от начала строки. Это однозначно и дёшево.
// Протокол LSP по умолчанию считает колонки в UTF-16 code units — для него есть
// отдельные преобразования. Визуальные колонки (табы, широкие символы) — забота
// слоя отображения, не ядра.

#include <compare>
#include <cstddef>

#include "core/piece_tree.hpp"

namespace b3ed {

struct TextPosition {
    std::size_t line = 0;
    std::size_t column = 0;  // байты UTF-8 от начала строки

    friend constexpr auto operator<=>(const TextPosition&, const TextPosition&) = default;
};

// offset → (line, column). offset > size() обрезается до size().
TextPosition position_of(const TextSnapshot& text, std::size_t offset) noexcept;

// (line, column) → offset. Строка за концом текста → последняя строка,
// колонка за концом строки → конец строки (позиция '\n').
std::size_t offset_of(const TextSnapshot& text, TextPosition pos) noexcept;

// Колонка в UTF-16 code units для байтовой позиции (для LSP).
// Если column указывает внутрь многобайтовой последовательности, считается
// позиция начала этого символа.
std::size_t utf16_column(const TextSnapshot& text, TextPosition pos);

// Обратное преобразование: UTF-16 колонка → байтовая позиция в строке line.
// Колонка внутри суррогатной пары → начало символа; за концом строки → конец строки.
TextPosition position_from_utf16(const TextSnapshot& text, std::size_t line,
                                 std::size_t utf16_col);

}  // namespace b3ed
