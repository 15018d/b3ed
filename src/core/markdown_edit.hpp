// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Структура списков Markdown для атомарных правок Enter, Tab и чекбоксов.
#include <optional>

#include "core/indent.hpp"
namespace b3ed {
struct MarkdownPrefix {
    std::size_t indent = 0;
    std::size_t finish = 0;
    std::optional<std::size_t> checkbox;
    std::string continuation;
};
std::optional<MarkdownPrefix> markdown_prefix(std::string_view line);
bool markdown_prose_at(const TextSnapshot& text, std::size_t line);
struct MarkdownBreak {
    std::size_t start = 0;
    std::size_t finish = 0;
    std::string text;
};
std::optional<MarkdownBreak> markdown_break(const TextSnapshot& text, std::size_t caret);
}  // namespace b3ed
