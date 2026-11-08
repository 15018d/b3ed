// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Близость строк: подсказки «did you mean» для конфигов; позже — нечёткий поиск
// для палитры команд и быстрого открытия файлов.

#include <cstddef>
#include <string>
#include <optional>
#include <string_view>
#include <vector>

namespace b3ed {

// Расстояние Левенштейна (вставка, удаление, замена байта).
std::size_t edit_distance(std::string_view a, std::string_view b);

// Ближайший кандидат к word, если он достаточно близок (порог — треть длины, минимум 2),
// иначе пустая строка. candidates — диапазон строк (std::string / string_view).
template <class Range>
std::string closest_match(std::string_view word, const Range& candidates) {
    std::string best;
    std::size_t best_d = (word.size() / 3 > 2 ? word.size() / 3 : 2) + 1;
    for (const auto& c : candidates) {
        const std::size_t d = edit_distance(word, c);
        if (d < best_d) {
            best_d = d;
            best = std::string(c);
        }
    }
    return best;
}

// Нечёткое сопоставление (палитра команд, быстрое открытие файлов): все символы
// запроса должны встретиться в кандидате по порядку, без учёта регистра.
// Оценка — как у fzf / VS Code: бонус за начало слова (после пробела, '_', '.', '/',
// '-', переход в CamelCase) и за подряд идущие символы, штраф за пропуски.
struct FuzzyMatch {
    int score = 0;
    std::vector<std::size_t> positions;  // байтовые смещения совпавших символов в кандидате
};
std::optional<FuzzyMatch> fuzzy_match(std::string_view query, std::string_view candidate);

// Быстрый отсев без выделения памяти: может ли кандидат подойти (ASCII-запрос — проверка
// подпоследовательности без учёта регистра; не-ASCII — всегда true, решит fuzzy_match).
// Для больших списков (Ctrl+P по сотням тысяч путей): fuzzy_match — только для прошедших.
bool fuzzy_may_match(std::string_view query, std::string_view candidate) noexcept;

}  // namespace b3ed
