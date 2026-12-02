// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "plugins/selections.hpp"
#include <algorithm>
#include <utility>
#include "core/piece_tree.hpp"
#include "core/utf8.hpp"

namespace b3ed::plugins {
namespace {
constexpr std::size_t kMaxSelections = 1024;
constexpr std::size_t kSelectedTextBytes = std::size_t{64} * 1024;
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

void set_selected_text(json::Object& context, const TextSnapshot& snapshot) {
    auto* value = context.find("selections");
    auto* items = value ? value->as_array() : nullptr;
    if (!items) return;
    const auto boundary = [&](std::size_t offset) {
        return offset == snapshot.size() || !utf8::is_continuation(static_cast<unsigned char>(snapshot.at(offset)));
    };
    auto remaining = kSelectedTextBytes;
    for (auto& item : *items) {
        const auto* start = item.find("start");
        const auto* finish = item.find("finish");
        if (!start || !finish) continue;
        const auto begin = start->as_integer().value_or(-1);
        const auto end = finish->as_integer().value_or(-1);
        if (begin < 0 || end < begin || !std::cmp_less_equal(end, snapshot.size())) continue;
        const auto offset = static_cast<std::size_t>(begin);
        const auto length = static_cast<std::size_t>(end - begin);
        if (length > remaining || !boundary(offset) || !boundary(offset + length)) continue;
        remaining -= length;
        auto text = snapshot.substr(offset, length);
        if (utf8::is_valid(text)) item.as_object()->set("text", std::move(text));
    }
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
