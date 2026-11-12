// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Расширенные графемные кластеры Unicode 18.0.0 / UAX #29 revision 49.
// Невалидный байт UTF-8 — отдельная единица с границами с обеих сторон.
#include <cstddef>
#include <cstdint>
#include <string_view>
#include "core/text_nav.hpp"

namespace b3ed::grapheme {
// Последовательная сегментация без выделений памяти; один вызов на кодовую точку.
class State {
public:
    bool boundary_before(char32_t cp, bool invalid = false) noexcept;
private:
    std::uint8_t previous_ = 0;
    bool started_ = false;
    bool regional_odd_ = false;
    bool pictographic_extend_ = false;
    bool pictographic_zwj_ = false;
    bool linker_extend_ = false;
};

// Ближайшие границы строго справа/слева от pos (на краях — край текста).
// Поддерживают произвольную байтовую позицию, включая середину UTF-8/графемы.
std::size_t next(const TextSnapshot& text, std::size_t pos);
std::size_t previous(const TextSnapshot& text, std::size_t pos);
std::size_t next(std::string_view text, std::size_t pos);
std::size_t previous(std::string_view text, std::size_t pos);
// Границы не дальше/не раньше pos; если pos уже на границе, сохраняется.
std::size_t floor(const TextSnapshot& text, std::size_t pos);
std::size_t ceil(const TextSnapshot& text, std::size_t pos);
std::size_t floor(std::string_view text, std::size_t pos);
std::size_t ceil(std::string_view text, std::size_t pos);
// Диапазон Backspace/Delete у каретки; из середины кластера охватывает его целиком.
TextRange backward_range(const TextSnapshot& text, std::size_t pos);
TextRange forward_range(const TextSnapshot& text, std::size_t pos);
bool is_boundary(const TextSnapshot& text, std::size_t pos);
bool is_boundary(std::string_view text, std::size_t pos);
}  // namespace b3ed::grapheme
