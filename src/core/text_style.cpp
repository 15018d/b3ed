// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/text_style.hpp"

namespace b3ed {
namespace {

// Синонимы из разных наборов запросов (tree-sitter, nvim-treesitter, Helix).
struct Alias {
    std::string_view name;
    Style style;
};
constexpr Alias kAliases[] = {
    {"escape", Style::kEscape},          {"float", Style::kNumber},
    {"boolean", Style::kConstant},       {"character", Style::kString},
    {"constructor", Style::kType},       {"preproc", Style::kMacro},
    {"include", Style::kKeyword},        {"conditional", Style::kKeyword},
    {"repeat", Style::kKeyword},         {"exception", Style::kKeyword},
    {"delimiter", Style::kPunctuation},  {"method", Style::kFunction},
    {"field", Style::kProperty},         {"parameter", Style::kParameter},
    {"namespace", Style::kModule},       {"string.special", Style::kString},
    {"function.method", Style::kFunction}, {"punctuation.special", Style::kOperator},
};

std::optional<Style> exact(std::string_view name) {
    for (std::size_t i = 1; i < kStyleCount; ++i)
        if (kStyleNames[i] == name) return static_cast<Style>(i);
    for (const Alias& a : kAliases)
        if (a.name == name) return a.style;
    return std::nullopt;
}

}  // namespace

std::optional<Style> style_for_capture(std::string_view capture) {
    // Отрезаем хвост по точкам, пока не найдём известное имя.
    for (std::string_view name = capture;;) {
        if (auto s = exact(name)) return s;
        const std::size_t dot = name.rfind('.');
        if (dot == std::string_view::npos) return std::nullopt;
        name = name.substr(0, dot);
    }
}

}  // namespace b3ed
