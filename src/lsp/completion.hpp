// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Автодополнение LSP без окна: разбор ответа textDocument/completion, сниппеты, порядок
// элементов для набранного префикса. Тестируется без сервера.

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/fuzzy.hpp"
#include "core/json.hpp"
#include "core/piece_tree.hpp"
#include "core/text_change.hpp"
#include "lsp/protocol.hpp"

namespace b3ed::lsp {

// Сниппет LSP ("square(${1:int x})") → обычный текст ("square(int x)") и что выделить после
// вставки: текст первой позиции ($1, иначе — место $0); nullopt — каретка в конце.
struct Snippet {
    std::string text;
    std::optional<std::pair<std::size_t, std::size_t>> placeholder;  // [start, end) в text
};
Snippet expand_snippet(std::string_view snippet);

struct CompletionItem {
    std::string label;
    std::string detail;  // тип, сигнатура — приглушённо справа
    std::string kind;    // короткая метка вида: "fn", "var", "cls"...
    std::string filter;  // по чему фильтровать (filterText или label)
    std::string sort;    // порядок при равной оценке (sortText или label)
    std::string insert;  // что вставить (сниппет уже развёрнут)
    std::optional<std::pair<std::size_t, std::size_t>> placeholder;  // выделить в insert
    std::optional<std::string> snippet_source;
    // Начало заменяемого (textEdit; смещение в тексте запроса); nullopt — начало слова.
    std::optional<std::size_t> edit_start;
    std::optional<std::size_t> edit_end;
    struct Edit {
        std::size_t start = 0;
        std::size_t end = 0;
        std::string text;
    };
    std::vector<Edit> additional;  // additionalTextEdits (#include и т. п.), в тексте запроса
};

struct CompletionList {
    std::vector<CompletionItem> items;
    bool incomplete = false;  // сервер отдал не всё: при наборе — спросить заново
};
CompletionList parse_completion(const json::Value& result, const TextSnapshot& text, Encoding enc);

// Перенести диапазоны ответа через правки дополняемого слова, сделанные после запроса.
void rebase_completion(CompletionList& list, std::span<const TextChange> changes);

struct SignatureHelp {
    std::string text;
    std::optional<std::pair<std::size_t, std::size_t>> parameter;
};
// Диапазоны label всегда в UTF-16, независимо от positionEncoding сервера.
SignatureHelp parse_signature_help(const json::Value& result);

// Элементы для префикса (набранная часть слова): подходящие по filter, лучшие — первыми.
struct RankedItem {
    std::size_t index = 0;
    FuzzyMatch match;  // совпавшие символы label (для подсветки)
};
std::vector<RankedItem> rank_completion(const std::vector<CompletionItem>& items,
                                        std::string_view prefix);

// Символы идентификатора (слово, которое дополняем): буквы, цифры, '_', '$', не-ASCII.
bool is_word_byte(char c) noexcept;

}  // namespace b3ed::lsp
