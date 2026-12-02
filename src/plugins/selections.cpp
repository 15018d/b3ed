// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "plugins/selections.hpp"
#include <algorithm>

namespace b3ed::plugins {
namespace {
constexpr std::size_t kMaxSelections = 1024;
}

void set_selection_context(json::Object& context, const SelectionSet* selections) {
    json::Array items;
    if (selections) {
        const auto count = std::min(selections->size(), kMaxSelections);
        const auto primary = selections->primary_index();
        items.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            // Последнее место оставляем основному выделению, если оно за пределом.
            const auto index = i + 1 == count && primary >= count ? primary : i;
            const auto& selection = (*selections)[index];
            json::Object item;
            item.set("start", static_cast<std::int64_t>(selection.start()));
            item.set("finish", static_cast<std::int64_t>(selection.end()));
            item.set("anchor", static_cast<std::int64_t>(selection.anchor));
            item.set("head", static_cast<std::int64_t>(selection.head));
            item.set("primary", index == primary);
            items.emplace_back(std::move(item));
        }
    }
    context.set("selections", std::move(items));
    context.set("selections_truncated", selections && selections->size() > kMaxSelections);
}

bool selections_match(const json::Value& context, const SelectionSet& current) {
    const auto* truncated = context.find("selections_truncated");
    const auto* saved = context.find("selections");
    if (!truncated || truncated->as_bool() != false || !saved || !saved->as_array()) return false;
    const auto& items = *saved->as_array();
    if (items.size() != current.size()) return false;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto* anchor = items[i].find("anchor");
        const auto* head = items[i].find("head");
        const auto* primary = items[i].find("primary");
        if (!anchor || anchor->as_integer() != static_cast<std::int64_t>(current[i].anchor) ||
            !head || head->as_integer() != static_cast<std::int64_t>(current[i].head) ||
            !primary || primary->as_bool() != (i == current.primary_index())) return false;
    }
    return true;
}
}  // namespace b3ed::plugins
