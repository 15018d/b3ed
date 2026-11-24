// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Форматированный документ без HTML: данные проверяются до передачи виджетам.
#include "core/json.hpp"
#include <cstddef>
namespace b3ed::plugins {
struct SourceRange { std::size_t start = 0; std::size_t finish = 0; };
enum class SpanStyle : std::uint8_t { Normal, Strong, Emphasis, Code, Link, Strike };
struct DocumentSpan { std::string text; SpanStyle style = SpanStyle::Normal; };
enum class BlockKind : std::uint8_t { Paragraph, Heading, Code, Quote, List, Rule, TableRow };
struct DocumentBlock {
    BlockKind kind = BlockKind::Paragraph;
    int level = 1;
    std::vector<DocumentSpan> spans;
    std::optional<SourceRange> source;
    std::vector<std::vector<DocumentSpan>> cells;
};
struct NavigationItem { std::string label; std::string group; SourceRange source; };
struct DocumentViewSpec { std::vector<DocumentBlock> blocks; std::vector<NavigationItem> navigation; };
Result<DocumentViewSpec> parse_document_view(const json::Value& options);
Status validate_document_view(const DocumentViewSpec& view, std::string_view source);
std::size_t document_view_bytes(const DocumentViewSpec& view) noexcept;
}
