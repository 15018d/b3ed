// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/completions.hpp"
#include "core/utf8.hpp"
#include <algorithm>
namespace b3ed::plugins {
Result<CompletionSpec> parse_completions(const json::Value& value, std::string_view source) {
    const auto* start = value.find("start"); const auto* finish = value.find("finish"); const auto* items = value.find("items");
    if (!value.as_object() || value.as_object()->size() != 3 || !start || !start->is_integer() || !finish || !finish->is_integer() ||
        !items || !items->as_array() || items->as_array()->size() > 128) return Error{0, "Completions require start, finish and up to 128 items"};
    const auto begin = start->as_integer().value_or(-1); const auto end = finish->as_integer().value_or(-1);
    if (begin < 0 || end < begin || static_cast<std::uint64_t>(end) > source.size()) return Error{0, "Invalid completion range"};
    const auto boundary = [source](std::size_t at) { return at == source.size() || !utf8::is_continuation(static_cast<unsigned char>(source[at])); };
    CompletionSpec result; result.range = {static_cast<std::size_t>(begin), static_cast<std::size_t>(end)};
    if (!boundary(result.range.start) || !boundary(result.range.finish)) return Error{0, "Completion range splits UTF-8"};
    std::size_t bytes = 0;
    for (const auto& item : *items->as_array()) {
        const auto* label = item.find("label"); const auto* detail = item.find("detail"); const auto* text = item.find("text"); const auto* snippet = item.find("snippet");
        if (!item.as_object()) return Error{0, "Completion item must be an object"};
        for (const auto& [key, unused] : *item.as_object())
            if (key != "label" && key != "detail" && key != "text" && key != "snippet") return Error{0, "Unknown completion field"};
        const auto single = [](const json::Value* field, std::size_t limit) {
            return field && field->as_string() && field->as_string()->size() <= limit && utf8::is_valid(*field->as_string()) &&
                std::ranges::none_of(*field->as_string(), [](unsigned char c) { return c < 32 || c == 127; });
        };
        if (!item.as_object() || !single(label, 256) || label->as_string()->empty() || (detail && !single(detail, 512)) ||
            !text || !text->as_string() || text->as_string()->size() > 8192 || !utf8::is_valid(*text->as_string()) ||
            std::ranges::any_of(*text->as_string(), [](unsigned char c) { return (c < 32 && c != '\n' && c != '\t') || c == 127; }) ||
            (snippet && !snippet->as_bool())) return Error{0, "Invalid completion item"};
        result.items.push_back({*label->as_string(), detail ? *detail->as_string() : "", *text->as_string(), snippet && snippet->as_bool() == true});
        bytes += result.items.back().label.size() + result.items.back().detail.size() + result.items.back().text.size();
        if (bytes > std::size_t{128} * 1024) return Error{0, "Completions exceed 128 KiB"};
    }
    return result;
}
}
