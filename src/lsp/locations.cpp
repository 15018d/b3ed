// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/locations.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <tuple>
#include <utility>

#include "core/text_position.hpp"

namespace b3ed::lsp {
namespace {

std::optional<std::size_t> coordinate(const json::Value* position, std::string_view key) {
    const json::Value* field = position ? position->find(key) : nullptr;
    const auto value = field ? field->as_integer() : std::nullopt;
    // LSP uinteger: 0 .. 2^31 - 1 (также не переполняется показ координат + 1).
    if (!value || *value < 0 || *value > 0x7FFFFFFF) return std::nullopt;
    return static_cast<std::size_t>(*value);
}

}  // namespace

std::vector<Location> parse_locations(const json::Value& result) {
    std::vector<Location> locations;
    std::set<std::tuple<std::filesystem::path, std::size_t, std::size_t, std::size_t, std::size_t>>
        seen;
    const auto add = [&](const json::Value& value) {
        const json::Value* uri = value.find("uri");
        const json::Value* range = value.find("range");
        if (!uri) {
            uri = value.find("targetUri");
            range = value.find("targetSelectionRange");
        }
        if (!uri || !uri->as_string() || !range) return;
        const auto path = path_from_uri(*uri->as_string());
        if (!path || !path->is_absolute() ||
            path->native().find(std::filesystem::path::value_type{}) !=
                std::filesystem::path::string_type::npos)
            return;
        const json::Value* start = range->find("start");
        const json::Value* end = range->find("end");
        const auto line = coordinate(start, "line");
        const auto character = coordinate(start, "character");
        const auto end_line = coordinate(end, "line");
        const auto end_character = coordinate(end, "character");
        if (!line || !character || !end_line || !end_character ||
            std::tie(*end_line, *end_character) < std::tie(*line, *character))
            return;
        const auto normalized = path->lexically_normal();
        if (!seen.emplace(normalized, *line, *character, *end_line, *end_character).second) return;
        locations.push_back({normalized, *line, *character, *end_line, *end_character});
    };
    if (const json::Array* list = result.as_array()) {
        for (const json::Value& value : *list) add(value);
    } else if (result.is_object()) {
        add(result);
    }
    return locations;
}

OffsetRange location_range(const TextSnapshot& text, const Location& location, Encoding encoding) {
    const auto offset = [&](std::size_t line, std::size_t character) {
        if (line >= text.line_count()) return text.size();
        const TextPosition position = encoding == Encoding::kUtf16
                                          ? position_from_utf16(text, line, character)
                                          : TextPosition{line, character};
        return offset_of(text, position);
    };
    return {
        offset(location.line, location.character),
        offset(location.end_line, location.end_character),
    };
}

}  // namespace b3ed::lsp
