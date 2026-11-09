// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/workspace_edit.hpp"

#include <algorithm>
#include <set>

#include "core/line_endings.hpp"
#include "core/utf8.hpp"

namespace b3ed::lsp {
namespace {

Result<Location> parse_edit_location(std::string_view uri, const json::Value* range) {
    if (!range) return Error{0, "Text edit has no range"};
    json::Object value;
    value.set("uri", std::string(uri));
    value.set("range", *range);
    const auto locations = parse_locations(value);
    if (locations.size() != 1) return Error{0, "Invalid text edit URI or range"};
    return locations.front();
}

Result<OffsetRange> strict_range(const TextSnapshot& text, const Location& location,
                                 Encoding encoding) {
    const auto range = location_range(text, location, encoding);
    const auto matches = [&](std::size_t offset, std::size_t line, std::size_t character) {
        if (offset < text.size() &&
            utf8::is_continuation(static_cast<unsigned char>(text.at(offset))))
            return false;
        const json::Value position = to_position(text, offset, encoding);
        const auto* li = position.find("line");
        const auto* ch = position.find("character");
        return li && ch && li->as_integer() == static_cast<std::int64_t>(line) &&
               ch->as_integer() == static_cast<std::int64_t>(character);
    };
    if (!matches(range.start, location.line, location.character) ||
        !matches(range.end, location.end_line, location.end_character))
        return Error{0, "Text edit range is outside the document or splits a character"};
    return range;
}

}  // namespace

Result<std::vector<DocumentEdit>> parse_workspace_edit(const json::Value& result) {
    std::vector<DocumentEdit> documents;
    if (result.is_null()) return documents;
    if (!result.is_object()) return Error{0, "Invalid WorkspaceEdit"};
    std::set<std::filesystem::path> seen;
    const auto add = [&](std::string_view uri, const json::Value& edits,
                         std::optional<std::int64_t> version) -> Status {
        // Проверяем URI даже для пустого списка правок.
        json::Object zero;
        json::Object point;
        point.set("line", 0);
        point.set("character", 0);
        zero.set("start", point);
        zero.set("end", std::move(point));
        const json::Value zero_range(std::move(zero));
        const auto origin = parse_edit_location(uri, &zero_range);
        if (!origin) return origin.error();
        const auto* list = edits.as_array();
        if (!list) return Error{0, "Text edits must be an array"};
        if (!seen.insert(origin->path).second)
            return Error{0, "Repeated document in WorkspaceEdit"};
        DocumentEdit document{.path = origin->path, .version = version, .edits = {}};
        for (const auto& value : *list) {
            const auto location = parse_edit_location(uri, value.find("range"));
            const json::Value* text = value.find("newText");
            if (!location) return location.error();
            if (!text || !text->as_string() || !utf8::is_valid(*text->as_string()))
                return Error{0, "Text edit has invalid newText"};
            if (value.find("annotationId"))
                return Error{0, "Annotated text edits are not supported"};
            std::string normalized = *text->as_string();
            normalize_to_lf(normalized);
            document.edits.push_back({*location, std::move(normalized)});
        }
        if (!document.edits.empty()) documents.push_back(std::move(document));
        return {};
    };
    if (const json::Value* changes = result.find("documentChanges")) {
        const auto* list = changes->as_array();
        if (!list) return Error{0, "documentChanges must be an array"};
        for (const auto& value : *list) {
            if (value.find("kind"))
                return Error{0, "File operations in WorkspaceEdit are not supported"};
            const json::Value* document = value.find("textDocument");
            const json::Value* uri = document ? document->find("uri") : nullptr;
            const json::Value* version = document ? document->find("version") : nullptr;
            const json::Value* edits = value.find("edits");
            if (!uri || !uri->as_string() || !version || !edits)
                return Error{0, "Invalid TextDocumentEdit"};
            std::optional<std::int64_t> number;
            if (!version->is_null()) {
                number = version->as_integer();
                if (!number || *number < 0 || *number > 0x7FFFFFFF)
                    return Error{0, "Invalid document version"};
            }
            if (const auto status = add(*uri->as_string(), *edits, number); !status)
                return status.error();
        }
    } else if (const json::Value* plain_changes = result.find("changes")) {
        const auto* object = plain_changes->as_object();
        if (!object) return Error{0, "changes must be an object"};
        for (const auto& [uri, edits] : *object)
            if (const auto status = add(uri, edits, std::nullopt); !status) return status.error();
    }
    return documents;
}

Result<std::vector<TextReplacement>> plan_text_edits(const std::vector<ServerTextEdit>& edits,
                                                     const TextSnapshot& text, Encoding encoding) {
    std::vector<TextReplacement> plan;
    for (const auto& edit : edits) {
        const auto range = strict_range(text, edit.location, encoding);
        if (!range) return range.error();
        plan.push_back({{range->start, range->end}, edit.text});
    }
    std::ranges::stable_sort(plan, {},
                             [](const TextReplacement& edit) { return edit.range.start; });
    for (std::size_t i = 1; i < plan.size(); ++i)
        if (plan[i - 1].range.end > plan[i].range.start) return Error{0, "Overlapping text edits"};
    return plan;
}

Result<std::string> prepare_rename_name(const json::Value& result, const TextSnapshot& text,
                                        std::size_t caret, Encoding encoding,
                                        std::string fallback) {
    if (result.is_null()) return Error{0, "Symbol cannot be renamed"};
    if (const json::Value* behavior = result.find("defaultBehavior")) {
        if (behavior->as_bool() == true && !fallback.empty()) return fallback;
        return Error{0, "Symbol cannot be renamed"};
    }
    const json::Value* range = result.find("range");
    if (!range) range = &result;
    // Для проверки диапазона не требуется настоящий путь.
#ifdef _WIN32
    constexpr auto kUri = "file:///C:/rename";
#else
    constexpr auto kUri = "file:///rename";
#endif
    const auto location = parse_edit_location(kUri, range);
    if (!location) return location.error();
    const auto span = strict_range(text, *location, encoding);
    if (!span) return span.error();
    if (span->start == span->end || caret < span->start || caret > span->end)
        return Error{0, "Invalid prepareRename range"};
    if (const json::Value* name = result.find("placeholder");
        name && name->as_string() && !name->as_string()->empty()) {
        if (!utf8::is_valid(*name->as_string()) ||
            name->as_string()->find_first_of("\r\n") != std::string::npos)
            return Error{0, "Invalid prepareRename placeholder"};
        return *name->as_string();
    }
    return text.substr(span->start, span->end - span->start);
}

}  // namespace b3ed::lsp
