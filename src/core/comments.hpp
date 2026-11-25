// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Построчные комментарии: план над снимком, без знания языков, UI и файлов.
#include "core/replace.hpp"
#include "core/comment_style.hpp"

namespace b3ed {
// Диапазоны — по выделениям; пустые каретки обрабатываются вызывающим как строки.
// Снимает окружающие маркеры либо оборачивает диапазон; запрещает вложенные маркеры
// и недопустимое '--' в XML. Ошибка не оставляет частичного плана.
Result<std::vector<TextReplacement>> plan_toggle_block_comments(const TextSnapshot& text,
    std::span<const TextRange> ranges, const BlockComment& delimiters);
// lines — отсортированные уникальные номера затронутых строк.
// Все непустые строки закомментированы — убрать один маркер и не более одного пробела.
// Иначе вставить маркер с пробелом после отступа каждой непустой строки.
// Если выбраны только пустые/пробельные строки, комментарии вставляются и в них.
std::vector<TextReplacement> plan_toggle_line_comments(const TextSnapshot& text,
                                                       std::span<const std::size_t> lines,
                                                       std::string_view prefix);
}  // namespace b3ed
