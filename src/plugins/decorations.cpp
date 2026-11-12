// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/decorations.hpp"
#include "core/utf8.hpp"
#include <algorithm>
#include <utility>

namespace b3ed::plugins {
namespace {
bool id_ok(std::string_view id) {
    return !id.empty() && id.size() <= 80 && id.front() >= 'a' && id.front() <= 'z' &&
        std::ranges::all_of(id, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'; });
}
}
Result<DecorationOperation> parse_decorations(const json::Value& value, bool clear) {
    if (!value.as_object()) return Error{0, "Decoration options must be an object"};
    for (const auto& [key, unused] : *value.as_object())
        if (key != "id" && (clear || (key != "ranges" && key != "style" && key != "color")))
            return Error{0, "Unknown decoration option: " + key};
    const auto* id = value.find("id");
    if (!id || !id->as_string() || !id_ok(*id->as_string())) return Error{0, "Invalid decoration id"};
    DecorationOperation result; result.id = *id->as_string();
    if (clear) return result;
    DecorationStyle style = DecorationStyle::Background;
    DecorationColor color = DecorationColor::Accent;
    if (const auto* field = value.find("style")) {
        if (field->as_string() == nullptr) return Error{0, "Decoration style must be a string"};
        if (*field->as_string() == "underline") style = DecorationStyle::Underline;
        else if (*field->as_string() != "background") return Error{0, "Unknown decoration style"};
    }
    if (const auto* field = value.find("color")) {
        if (!field->as_string()) return Error{0, "Decoration color must be a theme role"};
        const auto& name = *field->as_string();
        if (name == "error") color = DecorationColor::Error;
        else if (name == "warning") color = DecorationColor::Warning;
        else if (name == "info") color = DecorationColor::Info;
        else if (name == "hint") color = DecorationColor::Hint;
        else if (name != "accent") return Error{0, "Unknown decoration color"};
    }
    const auto* ranges = value.find("ranges");
    if (!ranges) return Error{0, "Missing decoration ranges"};
    // Пустая Lua-таблица неотличима от пустого JSON-объекта.
    if (ranges->as_object() && ranges->as_object()->empty()) return result;
    if (!ranges->as_array() || ranges->as_array()->size() > 512) return Error{0, "Expected up to 512 decoration ranges"};
    for (const auto& item : *ranges->as_array()) {
        const auto* begin = item.find("start");
        const auto* finish = item.find("finish");
        const auto start = begin ? begin->as_integer() : std::nullopt;
        const auto end = finish ? finish->as_integer() : std::nullopt;
        if (!item.as_object() || item.as_object()->size() != 2 || !begin || !begin->is_integer() || !finish || !finish->is_integer() ||
            !start || !end || *start < 0 || *end <= *start || !std::in_range<std::size_t>(*end))
            return Error{0, "Invalid decoration range (expected nonempty UTF-8 byte offsets)"};
        result.ranges.push_back({{static_cast<std::size_t>(*start), static_cast<std::size_t>(*end)}, style, color});
    }
    std::ranges::sort(result.ranges, {}, [](const auto& decoration) { return decoration.range.start; });
    std::size_t end = 0;
    for (const auto& decoration : result.ranges) {
        if (decoration.range.start < end) return Error{0, "Decoration ranges overlap"};
        end = decoration.range.end;
    }
    return result;
}
Status DecorationStore::apply(std::string_view owner, std::uint64_t buffer, const std::shared_ptr<Document>& document,
                              std::span<const DecorationOperation> operations) {
    if (!id_ok(owner) || buffer == 0 || !document || operations.size() > 64) return Error{0, "Invalid decoration owner, document or batch"};
    // Закрытый документ не удерживается подпиской и не занимает квоту следующего пакета.
    std::erase_if(buffers_, [](const auto& entry) { return entry.second.document.expired(); });
    const auto old = buffers_.find(buffer);
    if (old != buffers_.end() && old->second.document.lock() != document) return Error{0, "Decoration document changed"};
    Sets next = old == buffers_.end() ? Sets{} : old->second.sets;
    const auto& text = document->text();
    const auto boundary = [&](std::size_t at) {
        return at <= text.size() && (at == text.size() || !utf8::is_continuation(static_cast<unsigned char>(text.at(at))));
    };
    for (const auto& op : operations) {
        if (!id_ok(op.id) || op.ranges.size() > 512) return Error{0, "Invalid decoration set"};
        for (const auto& decoration : op.ranges)
            if (decoration.range.start >= decoration.range.end || !boundary(decoration.range.start) || !boundary(decoration.range.end))
                return Error{0, "Decoration range is outside the document or splits UTF-8"};
        const Key key{std::string(owner), op.id};
        if (op.ranges.empty()) next.erase(key);
        else next[key] = op.ranges;
    }
    std::size_t owned_here = 0;
    std::size_t owned = 0;
    std::size_t sets = 0;
    std::size_t ranges = 0;
    std::size_t here = 0;
    const auto count = [&](const Sets& entries, bool current) {
        for (const auto& [key, entries_ranges] : entries) {
            ++sets; ranges += entries_ranges.size();
            if (current) here += entries_ranges.size();
            if (key.first == owner) { ++owned; if (current) ++owned_here; }
        }
    };
    count(next, true);
    for (const auto& [id, entry] : buffers_) if (id != buffer) count(entry.sets, false);
    if (owned_here > 8 || owned > 32 || sets > 128 || here > 2048 || ranges > 8192)
        return Error{0, "Plugin decoration quota exceeded"};
    if (next.empty()) { remove_buffer(buffer); return {}; }
    auto& entry = buffers_[buffer];
    if (!entry.changed.connected()) {
        entry.document = document;
        entry.changed = document->on_change().connect([this, buffer](const DocumentChange&) { remove_buffer(buffer); });
    }
    entry.sets = std::move(next);
    rebuild(buffer);
    return {};
}
DecorationStore::Snapshot DecorationStore::snapshot(std::uint64_t buffer) const {
    const auto found = buffers_.find(buffer);
    return found == buffers_.end() || found->second.document.expired() ? nullptr : found->second.snapshot;
}
void DecorationStore::rebuild(std::uint64_t buffer) {
    const auto found = buffers_.find(buffer);
    if (found == buffers_.end()) return;
    auto snapshot = std::make_shared<std::vector<TextDecoration>>();
    for (const auto& [unused, ranges] : found->second.sets) snapshot->insert(snapshot->end(), ranges.begin(), ranges.end());
    found->second.snapshot = std::move(snapshot);
    if (on_changed) on_changed(buffer);
}
void DecorationStore::remove_buffer(std::uint64_t buffer) {
    if (buffers_.erase(buffer) != 0 && on_changed) on_changed(buffer);
}
void DecorationStore::remove_owner(std::string_view owner) {
    std::vector<std::uint64_t> changed;
    for (auto& [buffer, entry] : buffers_)
        if (std::erase_if(entry.sets, [&](const auto& set) { return set.first.first == owner; }) != 0) changed.push_back(buffer);
    for (const auto buffer : changed) {
        if (buffers_.at(buffer).sets.empty()) remove_buffer(buffer);
        else rebuild(buffer);
    }
}
void DecorationStore::clear() {
    std::vector<std::uint64_t> buffers;
    buffers.reserve(buffers_.size());
    for (const auto& [buffer, unused] : buffers_) buffers.push_back(buffer);
    buffers_.clear();
    if (on_changed) for (const auto buffer : buffers) on_changed(buffer);
}
}  // namespace b3ed::plugins
