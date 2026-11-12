// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/quick_pick.hpp"
#include "core/utf8.hpp"
#include <algorithm>
#include <set>

namespace b3ed::plugins {
namespace {
bool line(std::string_view value, std::size_t limit, bool empty = true) {
    return (empty || !value.empty()) && value.size() <= limit && utf8::is_valid(value) &&
        std::ranges::none_of(value, [](unsigned char byte) { return byte < 32 || byte == 127; });
}
}
Result<QuickPick> parse_quick_pick(const json::Value& value) {
    if (!value.as_object()) return Error{0, "quick_pick options must be an object"};
    QuickPick result;
    for (const auto& [key, item] : *value.as_object()) {
        if (key == "items") continue;
        if (key != "placeholder" && key != "initial_text") return Error{0, "Unknown quick_pick option: " + key};
        if (!item.as_string() || !line(*item.as_string(), 512)) return Error{0, "Invalid quick_pick text"};
        if (key == "placeholder") result.placeholder = *item.as_string();
        else result.initial_text = *item.as_string();
    }
    const auto* items = value.find("items");
    if (!items || !items->as_array() || items->as_array()->empty() || items->as_array()->size() > 512)
        return Error{0, "quick_pick requires 1 to 512 items"};
    std::set<std::string> ids;
    std::size_t bytes = result.placeholder.size() + result.initial_text.size();
    for (const auto& item : *items->as_array()) {
        if (!item.as_object()) return Error{0, "quick_pick items must be objects"};
        QuickPickItem entry;
        for (const auto& [key, field] : *item.as_object()) {
            if (key == "disabled") {
                if (!field.as_bool()) return Error{0, "quick_pick disabled must be boolean"};
                entry.disabled = *field.as_bool(); continue;
            }
            if (key != "id" && key != "label" && key != "detail" && key != "hint") return Error{0, "Unknown quick_pick item field: " + key};
            const std::size_t limit = key == "id" ? 128 : 1024;
            if (!field.as_string() || !line(*field.as_string(), limit, key != "id" && key != "label")) return Error{0, "Invalid quick_pick item text"};
            bytes += field.as_string()->size();
            if (key == "id") entry.id = *field.as_string();
            else if (key == "label") entry.label = *field.as_string();
            else if (key == "detail") entry.detail = *field.as_string();
            else entry.hint = *field.as_string();
        }
        if (entry.id.empty() || entry.label.empty() || !ids.insert(entry.id).second) return Error{0, "quick_pick items need unique ids and non-empty labels"};
        if (bytes > std::size_t{256} * 1024) return Error{0, "quick_pick text exceeds 256 KiB"};
        result.items.push_back(std::move(entry));
    }
    return result;
}
}  // namespace b3ed::plugins
