// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Раскраска текста: стили (группы подсветки) и источник раскраски для вида.
// Ядро не знает, откуда стили (tree-sitter, LSP semantic tokens, плагин), а вид —
// какие у стилей цвета (тема). Имена — как у захватов tree-sitter ("keyword",
// "string.escape"): по ним сопоставляются запросы и темы.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "core/piece_tree.hpp"

namespace b3ed {

enum class Style : std::uint8_t {
    kDefault,
    kComment,
    kKeyword,
    kString,
    kEscape,     // string.escape, escape
    kNumber,     // number, float
    kConstant,   // constant, boolean
    kConstantBuiltin,
    kType,
    kTypeBuiltin,
    kFunction,
    kFunctionBuiltin,
    kMacro,      // function.macro, preprocessor
    kVariable,
    kVariableBuiltin,  // this, self
    kParameter,
    kProperty,
    kAttribute,
    kTag,
    kLabel,
    kModule,
    kOperator,
    kPunctuation,
    kEmbedded,
    kCount_,
};
inline constexpr std::size_t kStyleCount = static_cast<std::size_t>(Style::kCount_);

// Имена стилей (ключи тем).
inline constexpr std::array<std::string_view, kStyleCount> kStyleNames{
    "default",  "comment",  "keyword",  "string",   "string.escape", "number",   "constant", "constant.builtin",
    "type",     "type.builtin", "function", "function.builtin", "function.macro", "variable", "variable.builtin",
    "variable.parameter", "property", "attribute", "tag", "label", "module", "operator", "punctuation", "embedded",
};

// Стиль по имени захвата tree-sitter: самый длинный известный префикс по точкам
// ("function.method.call" → function, "constant.builtin.boolean" → constant.builtin).
// Незнакомое — nullopt (захват не раскрашивает).
std::optional<Style> style_for_capture(std::string_view capture);

struct StyleSpan {
    std::size_t start = 0;  // байты [start, end)
    std::size_t end = 0;
    Style style = Style::kDefault;
    friend bool operator==(const StyleSpan&, const StyleSpan&) = default;
};

// Источник раскраски для вида (подсветка синтаксиса и т. п.). Вызывается из UI-потока.
class TextStyler {
public:
    TextStyler() = default;
    TextStyler(const TextStyler&) = delete;
    TextStyler& operator=(const TextStyler&) = delete;
    TextStyler(TextStyler&&) = delete;
    TextStyler& operator=(TextStyler&&) = delete;
    virtual ~TextStyler() = default;

    // Отрезки со стилями в [start, end): по возрастанию, без перекрытий; дыры — kDefault.
    virtual void styles(const TextSnapshot& text, std::size_t start, std::size_t end, std::vector<StyleSpan>& out) = 0;
    // Растёт, когда раскраска изменилась без правки текста (готов новый разбор) — перерисовать.
    virtual std::uint64_t revision() const noexcept = 0;
};

}  // namespace b3ed
