// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Простая свёртка регистра для регистронезависимого поиска.
//
// Важное свойство: свёртка сохраняет длину в байтах UTF-8 (заглавная и строчная
// буквы каждой пары кодируются одинаковым числом байт). Поэтому смещения в
// свёрнутом тексте совпадают со смещениями в исходном — поиск может работать
// по свёрнутой копии окна и сразу сообщать позиции в документе.
//
// Покрытие: ASCII, Latin-1, Latin Extended-A, греческий, кириллица (включая
// расширенную). TODO: полная таблица CaseFolding.txt (генерацией из UCD).

#include <string>
#include <string_view>

namespace b3ed {

// Строчный вариант кодовой точки (или она сама).
char32_t simple_fold(char32_t cp) noexcept;

// Свернуть регистр на месте. Невалидные байты не трогаются.
void fold_case(std::string& text);
std::string folded(std::string_view text);

}  // namespace b3ed
