// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/document_view.hpp"
#include "core/utf8.hpp"
#include <algorithm>
#include <array>
namespace b3ed::plugins {
namespace {
bool text_ok(const json::Value* value, std::size_t limit, bool multiline) {
    return value && value->as_string() && value->as_string()->size() <= limit && utf8::is_valid(*value->as_string()) &&
        std::ranges::none_of(*value->as_string(), [multiline](unsigned char c) {
            return (c < 32 && (!multiline || (c != '\n' && c != '\t'))) || c == 127;
        });
}
Result<SourceRange> range(const json::Value& value) {
    const auto* begin = value.find("start"); const auto* end = value.find("finish");
    if (!value.as_object() || value.as_object()->size() != 2 || !begin || !end || !begin->is_integer() || !end->is_integer())
        return Error{0, "Source range requires start and finish"};
    const auto start = begin->as_integer().value_or(-1); const auto finish = end->as_integer().value_or(-1);
    if (start < 0 || finish < start || finish > std::int64_t{1024} * 1024) return Error{0, "Invalid document source range"};
    return SourceRange{static_cast<std::size_t>(start), static_cast<std::size_t>(finish)};
}
}
Result<DocumentViewSpec> parse_document_view(const json::Value& options) {
    DocumentViewSpec result;
    const auto* blocks = options.find("blocks"); const auto* navigation = options.find("navigation");
    if (!blocks || !blocks->as_array() || blocks->as_array()->size() > 512 ||
        (navigation && (!navigation->as_array() || navigation->as_array()->size() > 256)))
        return Error{0, "Document view allows 512 blocks and 256 navigation items"};
    std::size_t span_count = 0;
    constexpr std::array kinds{"paragraph", "heading", "code", "quote", "list", "rule", "table_row"};
    constexpr std::array styles{"normal", "strong", "emphasis", "code", "link", "strike"};
    for (const auto& value : *blocks->as_array()) {
        const auto* kind = value.find("kind"); const auto* spans = value.find("spans");
        if (!value.as_object() || !text_ok(kind, 16, false) || !spans || !spans->as_array()) return Error{0, "Invalid document block"};
        for (const auto& [key, unused] : *value.as_object())
            if (key != "kind" && key != "spans" && key != "level" && key != "source" && key != "cells") return Error{0, "Unknown document block field"};
        const auto* found = std::ranges::find(kinds, *kind->as_string());
        if (found == kinds.end()) return Error{0, "Unknown document block kind"};
        DocumentBlock block; block.kind = static_cast<BlockKind>(found - kinds.begin());
        if (const auto* level = value.find("level")) {
            if (!level->is_integer() || level->as_integer().value_or(0) < 1 || level->as_integer().value_or(0) > 6)
                return Error{0, "Document level must be 1 to 6"};
            block.level = static_cast<int>(level->as_integer().value_or(1));
        }
        if (const auto* source = value.find("source")) { auto parsed = range(*source); if (!parsed) return parsed.error(); block.source = *parsed; }
        std::size_t block_bytes = 0;
        const auto parse_spans = [&](const json::Array& values, std::vector<DocumentSpan>& target) -> Status {
            for (const auto& span : values) {
                const auto* text = span.find("text"); const auto* style = span.find("style");
                if (!span.as_object() || span.as_object()->size() != (style ? 2U : 1U) || !text_ok(text, 32768, true) ||
                    (style && !text_ok(style, 16, false)) || ++span_count > 2048) return Error{0, "Invalid document span or span limit exceeded"};
                DocumentSpan item; item.text = *text->as_string();
                if (style) {
                    const auto* selected = std::ranges::find(styles, *style->as_string());
                    if (selected == styles.end()) return Error{0, "Unknown document span style"};
                    item.style = static_cast<SpanStyle>(selected - styles.begin());
                }
                block_bytes += item.text.size(); target.push_back(std::move(item));
            }
            return {};
        };
        if (const auto status = parse_spans(*spans->as_array(), block.spans); !status) return status.error();
        if (const auto* cells = value.find("cells")) {
            if (block.kind != BlockKind::TableRow || !cells->as_array() || cells->as_array()->empty() || cells->as_array()->size() > 12)
                return Error{0, "Only table rows accept 1 to 12 cells"};
            for (const auto& cell : *cells->as_array()) {
                if (!cell.as_array()) return Error{0, "Table cell must be an array of spans"};
                std::vector<DocumentSpan> parts;
                if (const auto status = parse_spans(*cell.as_array(), parts); !status) return status.error();
                block.cells.push_back(std::move(parts));
            }
            if (!block.spans.empty()) return Error{0, "Table cells replace block spans"};
        }
        if (block_bytes > 32768) return Error{0, "Document block exceeds 32 KiB"};
        result.blocks.push_back(std::move(block));
    }
    if (navigation) for (const auto& item : *navigation->as_array()) {
        const auto* label = item.find("label"); const auto* group = item.find("group"); const auto* source = item.find("source");
        if (!item.as_object() || item.as_object()->size() != 3 || !text_ok(label, 256, false) || label->as_string()->empty() ||
            !text_ok(group, 80, false) || !source) return Error{0, "Invalid document navigation item"};
        auto parsed = range(*source); if (!parsed) return parsed.error();
        result.navigation.push_back({*label->as_string(), *group->as_string(), *parsed});
    }
    if (document_view_bytes(result) > std::size_t{256} * 1024) return Error{0, "Document view exceeds 256 KiB"};
    return result;
}
Status validate_document_view(const DocumentViewSpec& view, std::string_view source) {
    const auto valid = [source](SourceRange r) {
        const auto boundary = [source](std::size_t at) { return at == source.size() || !utf8::is_continuation(static_cast<unsigned char>(source[at])); };
        return r.start <= r.finish && r.finish <= source.size() && boundary(r.start) && boundary(r.finish);
    };
    for (const auto& block : view.blocks) if (block.source && !valid(*block.source)) return Error{0, "Document block range splits UTF-8 or exceeds the source"};
    for (const auto& item : view.navigation) if (!valid(item.source)) return Error{0, "Navigation range splits UTF-8 or exceeds the source"};
    return {};
}
std::size_t document_view_bytes(const DocumentViewSpec& view) noexcept {
    std::size_t bytes = 0;
    for (const auto& block : view.blocks) {
        for (const auto& span : block.spans) bytes += span.text.size();
        for (const auto& cell : block.cells) for (const auto& span : cell) bytes += span.text.size();
    }
    for (const auto& item : view.navigation) bytes += item.label.size() + item.group.size();
    return bytes;
}
}
