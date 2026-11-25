// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Поиск с заменой: построение плана замен (чистые функции над снапшотом — можно
// выполнять в фоне) и его применение к документу одной правкой (один шаг undo).

#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/document.hpp"
#include "core/regex.hpp"
#include "core/search.hpp"
#include "core/selection.hpp"

namespace b3ed {

struct TextReplacement {
    TextRange range;
    std::string text;

    friend bool operator==(const TextReplacement&, const TextReplacement&) = default;
};

inline constexpr std::size_t kNoLimit = std::numeric_limits<std::size_t>::max();

// Замена подстроки: replacement вставляется буквально. Отмена и превышение max_bytes
// возвращают ошибку без частичного плана; limit ограничивает число найденных правок.
Result<std::vector<TextReplacement>> plan_replace(const TextSnapshot& text, std::string_view needle,
                                                  std::string_view replacement,
                                                  const SearchOptions& options, TextRange range,
                                                  std::size_t limit = kNoLimit,
                                                  const std::stop_token& stop = {},
                                                  std::size_t max_bytes = kNoLimit);

// Замена по регулярному выражению: в replacement работают $1, ${name}, \n, \U…\E и т. д.
// (см. RegexMatch::expand). Ошибка — при невалидном шаблоне замены или сбое сопоставления.
Result<std::vector<TextReplacement>> plan_regex_replace(
    const TextSnapshot& text, const Regex& regex, std::string_view replacement, TextRange range,
    std::size_t limit = kNoLimit, const std::stop_token& stop = {},
    std::size_t max_bytes = kNoLimit, bool full_context = false);

// Применить план одной правкой. Выделения переносятся через изменения и записываются
// в историю (undo вернёт их на место). Пустой план — ничего не делает.
Status apply_replacements(Document& doc, SelectionSet& sels, std::span<const TextReplacement> plan);

// Одно совпадение: основная каретка — в конце вставки; Undo возвращает выделение.
Status apply_selected_replacement(Document& doc, SelectionSet& sels, const TextReplacement& edit);

}  // namespace b3ed
