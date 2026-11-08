// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Навигация по тексту: границы символов, слов, строк.
//
// «Символ» здесь — кодовая точка UTF-8; невалидный байт считается отдельным символом,
// поэтому курсор никогда не застревает и не попадает внутрь валидной последовательности.
// TODO: графемные кластеры (UAX #29) — эмодзи с ZWJ, комбинируемые знаки.
//
// Классы символов для движения по словам:
//  * Word        — буквы и цифры любых алфавитов, '_';
//  * Whitespace  — пробелы и табы (без '\n');
//  * Punctuation — остальное ASCII и основные блоки знаков Unicode;
//  * Newline     — '\n'.

#include <cstddef>

#include "core/piece_tree.hpp"

namespace b3ed {

enum class CharClass { Word, Whitespace, Punctuation, Newline };

CharClass classify(char32_t cp) noexcept;

struct TextRange {
    std::size_t start = 0;
    std::size_t end = 0;

    constexpr std::size_t length() const noexcept { return end - start; }
    constexpr bool empty() const noexcept { return start == end; }
    friend constexpr bool operator==(const TextRange&, const TextRange&) = default;
};

// Кодовая точка, начинающаяся в pos (U+FFFD для невалидного байта), и её длина в байтах.
struct CodePointAt {
    char32_t cp = 0;
    std::size_t len = 0;  // 0, если pos >= size()
};
CodePointAt code_point_at(const TextSnapshot& text, std::size_t pos);

// Граница следующего / предыдущего символа. На краях текста возвращают pos.
std::size_t next_char(const TextSnapshot& text, std::size_t pos);
std::size_t prev_char(const TextSnapshot& text, std::size_t pos);

// Ctrl+→ / Ctrl+←: к концу следующего / началу предыдущего слова (или серии знаков).
// Перевод строки — отдельная остановка.
std::size_t word_end_right(const TextSnapshot& text, std::size_t pos);
std::size_t word_start_left(const TextSnapshot& text, std::size_t pos);

// Слово, содержащее pos или примыкающее к нему (для двойного клика и Ctrl+D).
// Пустой диапазон в pos, если рядом нет символов класса Word.
TextRange word_at(const TextSnapshot& text, std::size_t pos);

// Диапазон не граничит слева и справа с символами класса Word («целое слово»).
bool is_whole_word(const TextSnapshot& text, TextRange range);

// Начало строки, содержащей pos, и её конец (позиция '\n' или конец текста).
std::size_t line_start_at(const TextSnapshot& text, std::size_t pos);
std::size_t line_end_at(const TextSnapshot& text, std::size_t pos);

// «Умный Home»: к первому непробельному символу строки, а если курсор уже там —
// к началу строки.
std::size_t smart_home(const TextSnapshot& text, std::size_t pos);

}  // namespace b3ed
