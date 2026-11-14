// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Сниппеты TextMate/LSP: разворачивание текста, заполнители и преобразования.
// Переменные передаются снимком; модуль не читает файлы, окружение и буфер обмена.

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/indent.hpp"
#include "core/result.hpp"

namespace b3ed {

using SnippetVariables = std::map<std::string, std::string, std::less<>>;
class SnippetTransform;

struct SnippetFormat {
    std::string line_indent;
    IndentStyle indent;
};

struct SnippetField {
    std::uint32_t index = 0;
    TextRange range;
    std::vector<std::size_t> parents;
    std::shared_ptr<const std::vector<std::string>> choices;
    std::shared_ptr<const SnippetTransform> transform;
    std::size_t ordinal = 0;
};

struct ExpandedSnippet {
    std::string text;
    std::vector<SnippetField> fields;
};

inline constexpr std::size_t kMaxSnippetBytes = std::size_t{256} * 1024;
inline constexpr std::size_t kMaxSnippetFields = 512;

Result<ExpandedSnippet> expand_snippet_text(std::string_view source,
                                            const SnippetVariables& variables = {},
                                            const SnippetFormat& format = {});
Result<std::shared_ptr<const SnippetTransform>> compile_snippet_transform(
    const std::string& pattern, std::string replacement, std::string_view options);
Result<std::string> transform_snippet_value(const SnippetTransform& transform,
                                            std::string_view value);

}  // namespace b3ed
