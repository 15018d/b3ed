// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Символы снимка документа: имена и байтовые диапазоны из декларативных запросов.
// Сбор выполняется в потоке разбора; UI получает только готовые данные.
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "core/piece_tree.hpp"
#include "core/result.hpp"
#include "core/text_nav.hpp"
struct TSQuery;
struct TSTree;
namespace b3ed::syntax {
class Language;
struct DocumentSymbol {
    std::string name;
    std::string kind;
    TextRange range;
    TextRange selection;
    std::string container;
    std::size_t line = 0;
    friend bool operator==(const DocumentSymbol&, const DocumentSymbol&) = default;
};
struct SymbolIndex {
    static constexpr std::size_t kMaxSymbols = 2048;
    std::vector<DocumentSymbol> entries;
    bool truncated = false;
};
std::string_view symbol_kind_label(std::string_view kind);
// У каждого шаблона — ровно один @name и один @symbol.<kind>, без предикатов.
Status validate_symbol_query(const TSQuery* query);
std::optional<SymbolIndex> collect_symbols(const Language& language, const TSTree* tree,
                                           const TextSnapshot& text,
                                           const std::function<bool()>& cancelled = {});
}  // namespace b3ed::syntax
