// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/text_position.hpp"

#include <algorithm>
#include <string>

#include "core/utf8.hpp"

namespace b3ed {

TextPosition position_of(const TextSnapshot& text, std::size_t offset) noexcept {
    const std::size_t off = std::min(offset, text.size());
    const std::size_t line = text.line_of_offset(off);
    return {line, off - text.line_start(line)};
}

std::size_t offset_of(const TextSnapshot& text, TextPosition pos) noexcept {
    const std::size_t line = std::min(pos.line, text.line_count() - 1);
    const std::size_t start = text.line_start(line);
    const std::size_t end = text.line_end(line);
    return start + std::min(pos.column, end - start);
}

std::size_t utf16_column(const TextSnapshot& text, TextPosition pos) {
    const std::size_t line = std::min(pos.line, text.line_count() - 1);
    const std::string content = text.line(line);
    const std::size_t limit = std::min(pos.column, content.size());

    std::size_t units = 0;
    for (std::size_t i = 0; i < limit;) {
        const utf8::Decoded d = utf8::decode(content, i);
        if (i + d.len > limit) break;  // позиция внутри символа — считаем до его начала
        units += d.cp >= 0x10000 ? 2 : 1;
        i += d.len;
    }
    return units;
}

TextPosition position_from_utf16(const TextSnapshot& text, std::size_t line,
                                 std::size_t utf16_col) {
    const std::size_t l = std::min(line, text.line_count() - 1);
    const std::string content = text.line(l);

    std::size_t units = 0;
    std::size_t i = 0;
    while (i < content.size()) {
        const utf8::Decoded d = utf8::decode(content, i);
        const std::size_t w = d.cp >= 0x10000 ? 2 : 1;
        if (units + w > utf16_col) break;  // цель внутри суррогатной пары или ровно здесь
        units += w;
        i += d.len;
    }
    return {l, i};
}

}  // namespace b3ed
