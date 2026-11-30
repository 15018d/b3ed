// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// UTF-8 утилиты ядра. Весь текст в редакторе хранится как UTF-8;
// UTF-16 длины нужны для протокола LSP.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "core/result.hpp"

namespace b3ed::utf8 {

inline constexpr char32_t kReplacement = U'�';

struct Decoded {
    char32_t cp;   // кодовая точка (kReplacement, если последовательность невалидна)
    uint8_t  len;  // сколько байт поглощено (всегда >= 1, если pos < size)
};

// Декодирует одну кодовую точку начиная с байта pos.
// Невалидные последовательности (overlong, суррогаты, > U+10FFFF, обрывы)
// дают kReplacement и len = 1 — так текст можно безопасно продолжать читать.
Decoded decode(std::string_view s, std::size_t pos) noexcept;

// Записывает cp в out, возвращает количество байт (1..4) или 0 для невалидной точки.
std::size_t encode(char32_t cp, char out[4]) noexcept;

// Добавляет cp в конец строки (невалидные точки заменяются на U+FFFD).
void append(std::string& s, char32_t cp);

bool is_valid(std::string_view s) noexcept;
Result<bool> is_valid(std::string_view s, const std::function<bool()>& cancelled);

// Количество кодовых точек.
std::size_t length(std::string_view s) noexcept;

// Длина строки в UTF-16 code units (для LSP-позиций).
std::size_t utf16_length(std::string_view s) noexcept;

// Является ли байт продолжением многобайтовой последовательности (10xxxxxx).
constexpr bool is_continuation(unsigned char b) noexcept { return (b & 0xC0) == 0x80; }

}  // namespace b3ed::utf8
