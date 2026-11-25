// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "syntax/symbols.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>

#include "core/utf8.hpp"
#include "syntax/language.hpp"

namespace b3ed::syntax {
namespace {
std::string_view capture_name(const TSQuery* query, std::uint32_t id) {
    std::uint32_t length = 0;
    const auto* name = ts_query_capture_name_for_id(query, id, &length);
    return {name, length};
}
TextRange node_range(TSNode node) {
    return {ts_node_start_byte(node), ts_node_end_byte(node)};
}
std::string label(const TextSnapshot& text, TextRange range) {
    auto result = text.substr(range.start, std::min<std::size_t>(range.length(), 512));
    while (!result.empty() && !utf8::is_valid(result)) result.pop_back();
    std::ranges::replace_if(
        result, [](char c) { return static_cast<unsigned char>(c) < 32 || c == 127; }, ' ');
    const auto first = result.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    return result.substr(first, result.find_last_not_of(' ') - first + 1);
}
void containers(std::vector<DocumentSymbol>& entries) {
    std::ranges::sort(entries, [](const auto& a, const auto& b) {
        if (a.range.start != b.range.start) return a.range.start < b.range.start;
        if (a.range.end != b.range.end) return a.range.end > b.range.end;
        return a.selection.start < b.selection.start;
    });
    std::vector<std::size_t> parents;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        auto& symbol = entries[i];
        while (!parents.empty()) {
            const auto& parent = entries[parents.back()];
            if (parent.range.start <= symbol.range.start && parent.range.end >= symbol.range.end &&
                parent.range != symbol.range)
                break;
            parents.pop_back();
        }
        if (!parents.empty()) symbol.container = entries[parents.back()].name;
        parents.push_back(i);
    }
}
struct QueryBudget {
    const std::function<bool()>* cancelled{};
    std::chrono::steady_clock::time_point deadline;
    bool exhausted = false;
};
}  // namespace
std::string_view symbol_kind_label(std::string_view kind) {
    constexpr std::array kinds{
        std::pair{"class", "Class"},
        std::pair{"struct", "Struct"},
        std::pair{"enum", "Enum"},
        std::pair{"interface", "Interface"},
        std::pair{"function", "Function"},
        std::pair{"method", "Method"},
        std::pair{"constructor", "Constructor"},
        std::pair{"module", "Module"},
        std::pair{"type", "Type"},
        std::pair{"field", "Field"},
        std::pair{"target", "Target"},
        std::pair{"heading", "Heading"},
        std::pair{"element", "Element"},
        std::pair{"property", "Property"},
    };
    for (const auto& [id, title] : kinds)
        if (kind == id) return title;
    return {};
}
Status validate_symbol_query(const TSQuery* query) {
    for (std::uint32_t p = 0; p < ts_query_pattern_count(query); ++p) {
        std::uint32_t steps = 0;
        (void)ts_query_predicates_for_pattern(query, p, &steps);
        if (steps != 0) return Error{0, "Symbol queries do not support predicates"};
        std::size_t names = 0;
        std::size_t definitions = 0;
        for (std::uint32_t c = 0; c < ts_query_capture_count(query); ++c) {
            const auto count = ts_query_capture_quantifier_for_id(query, p, c);
            if (count == TSQuantifierZero) continue;
            if (count != TSQuantifierOne)
                return Error{0, "Symbol captures must occur exactly once per match"};
            const auto name = capture_name(query, c);
            if (name == "name")
                ++names;
            else if (name.starts_with("symbol.") && !symbol_kind_label(name.substr(7)).empty())
                ++definitions;
            else
                return Error{0, "Unknown symbol capture: " + std::string(name)};
        }
        if (names != 1 || definitions != 1)
            return Error{0, "Symbol patterns require @name and one @symbol.<kind>"};
    }
    return {};
}
std::optional<SymbolIndex> collect_symbols(const Language& language, const TSTree* tree,
                                           const TextSnapshot& text,
                                           const std::function<bool()>& cancelled) {
    SymbolIndex result;
    const auto* query = language.symbol_query();
    if (!query || !tree) return result;
    if (cancelled && cancelled()) return std::nullopt;
    const std::unique_ptr<TSQueryCursor, decltype(&ts_query_cursor_delete)> cursor(
        ts_query_cursor_new(), ts_query_cursor_delete);
    ts_query_cursor_set_match_limit(cursor.get(), 4096);
    QueryBudget budget{
        &cancelled,
        std::chrono::steady_clock::now() + std::chrono::milliseconds(100),
    };
    const TSQueryCursorOptions options{
        .payload = &budget,
        .progress_callback =
            [](TSQueryCursorState* state) {
                auto& b = *static_cast<QueryBudget*>(state->payload);
                if (*b.cancelled && (*b.cancelled)()) return true;
                b.exhausted = std::chrono::steady_clock::now() >= b.deadline;
                return b.exhausted;
            },
    };
    ts_query_cursor_exec_with_options(cursor.get(), query, ts_tree_root_node(tree), &options);
    TSQueryMatch match{};
    while (ts_query_cursor_next_match(cursor.get(), &match)) {
        if (cancelled && cancelled()) return std::nullopt;
        if (std::chrono::steady_clock::now() >= budget.deadline ||
            result.entries.size() == SymbolIndex::kMaxSymbols) {
            result.truncated = true;
            break;
        }
        TextRange range{};
        TextRange name{};
        std::string kind;
        for (std::uint16_t i = 0; i < match.capture_count; ++i) {
            const auto& capture = match.captures[i];
            const auto id = capture_name(query, capture.index);
            if (id == "name") {
                name = node_range(capture.node);
            } else {
                range = node_range(capture.node);
                kind = std::string(id.substr(7));
            }
        }
        if (name.empty() || range.start > name.start || range.end < name.end ||
            range.end > text.size())
            continue;
        auto title = label(text, name);
        if (title.empty()) continue;
        result.entries.push_back(
            {std::move(title), std::move(kind), range, name, {}, text.line_of_offset(name.start)});
    }
    if (cancelled && cancelled()) return std::nullopt;
    result.truncated = result.truncated || budget.exhausted ||
                       ts_query_cursor_did_exceed_match_limit(cursor.get());
    containers(result.entries);
    return result;
}
}  // namespace b3ed::syntax
