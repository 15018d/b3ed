// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Поиск подстроки в тексте документа.
//
// Работает потоком по кускам PieceTree без копирования всего текста: скользящее
// окно хранит хвост предыдущего куска длиной len(needle) − 1, поэтому совпадения на
// стыке кусков не теряются. Регистронезависимый режим использует case_fold
// (сохраняет длину в байтах — смещения совпадают с исходными).
//
// Регулярные выражения — отдельный модуль (PCRE2), см. ROADMAP.

#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <stop_token>
#include <string_view>
#include <vector>

#include "core/piece_tree.hpp"
#include "core/text_nav.hpp"

namespace b3ed {

struct SearchOptions {
    bool case_sensitive = true;
    bool whole_word = false;  // совпадение не должно граничить с символами класса Word
};

// Перебрать совпадения в диапазоне range по возрастанию. fn(TextRange) -> bool
// (false — остановиться). overlapping: искать и перекрывающиеся совпадения
// ("aa" в "aaa" — два), иначе следующее ищется после конца предыдущего.
void for_each_match(const TextSnapshot& text, std::string_view needle, TextRange range,
                    const SearchOptions& options, bool overlapping,
                    const std::function<bool(TextRange)>& fn, const std::stop_token& stop = {});

// Первое совпадение, начинающееся не раньше from.
std::optional<TextRange> find_next(const TextSnapshot& text, std::string_view needle,
                                   std::size_t from, const SearchOptions& options = {});

// Последнее совпадение, заканчивающееся не позже before.
std::optional<TextRange> find_prev(const TextSnapshot& text, std::string_view needle,
                                   std::size_t before, const SearchOptions& options = {});

// Все непересекающиеся совпадения (не больше limit).
std::vector<TextRange> find_all(const TextSnapshot& text, std::string_view needle,
                                const SearchOptions& options = {},
                                std::size_t limit = std::numeric_limits<std::size_t>::max());

}  // namespace b3ed
