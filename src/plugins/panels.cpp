// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/panels.hpp"
#include "core/utf8.hpp"
#include <algorithm>

namespace b3ed::plugins {
namespace {
bool id_ok(std::string_view id) {
    return !id.empty() && id.size() <= 80 && id.front() >= 'a' && id.front() <= 'z' &&
        std::ranges::all_of(id, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'; });
}
}
Result<PanelOperation> parse_panel(const json::Value& value, bool close) {
    if (!value.as_object()) return Error{0, "Panel options must be an object"};
    PanelOperation result; result.close = close;
    for (const auto& [key, field] : *value.as_object()) {
        if (key == "id" || (!close && (key == "title" || key == "text"))) {
            if (!field.as_string()) return Error{0, "Panel text fields must be strings"};
            if (key == "id") result.id = *field.as_string();
            else if (key == "title") result.title = *field.as_string();
            else result.text = *field.as_string();
        } else if (!close && (key == "append" || key == "show" || key == "focus")) {
            if (!field.as_bool()) return Error{0, "Panel flags must be boolean"};
            if (key == "append") result.append = *field.as_bool();
            else if (key == "show") result.show = *field.as_bool();
            else result.focus = *field.as_bool();
        } else { return Error{0, "Unknown panel option: " + key}; }
    }
    if (!id_ok(result.id)) return Error{0, "Invalid panel id"};
    if (close) return result;
    if (result.title.empty() || result.title.size() > 256 || !utf8::is_valid(result.title) ||
        std::ranges::any_of(result.title, [](unsigned char c) { return c < 32 || c == 127; })) return Error{0, "Invalid panel title"};
    if (result.text.size() > 65536 || !utf8::is_valid(result.text) ||
        std::ranges::any_of(result.text, [](unsigned char c) { return (c < 32 && c != '\n' && c != '\t') || c == 127; })) return Error{0, "Invalid panel text (maximum 64 KiB, LF and tabs allowed)"};
    if (result.focus && !result.show) return Error{0, "Panel focus requires show=true"};
    return result;
}
Status PanelStore::apply(std::string_view owner, std::span<const PanelOperation> operations) {
    if (!id_ok(owner) || operations.size() > 64) return Error{0, "Invalid panel owner or batch"};
    auto next = panels_;
    for (const auto& op : operations) {
        const Key key{std::string(owner), op.id};
        if (op.close) { next.erase(key); continue; }
        auto& panel = next[key]; panel.owner = owner; panel.id = op.id; panel.title = op.title;
        if (op.append) panel.text += op.text;
        else panel.text = op.text;
        if (panel.text.size() > std::size_t{256} * 1024) return Error{0, "Panel text exceeds 256 KiB"};
        std::size_t owned = 0;
        std::size_t bytes = 0;
        for (const auto& [unused, entry] : next) { owned += entry.owner == owner ? 1U : 0U; bytes += entry.text.size(); }
        if (owned > 8 || next.size() > 64 || bytes > std::size_t{2} * 1024 * 1024) return Error{0, "Plugin panel quota exceeded"};
    }
    panels_ = std::move(next); return {};
}
void PanelStore::remove_owner(std::string_view owner) {
    std::erase_if(panels_, [&](const auto& entry) { return entry.second.owner == owner; });
}
const Panel* PanelStore::find(const Key& key) const {
    const auto found = panels_.find(key); return found == panels_.end() ? nullptr : &found->second;
}
}  // namespace b3ed::plugins
