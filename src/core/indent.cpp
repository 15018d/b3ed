// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/indent.hpp"

#include <algorithm>
#include <array>

namespace b3ed {

std::size_t previous_indent_stop(const TextSnapshot& text, std::size_t pos, int width) {
    pos = std::min(pos, text.size());
    const std::size_t start = line_start_at(text, pos);
    const auto step = static_cast<std::size_t>(std::max(1, width));
    std::size_t column = 0;
    std::size_t offset = start;
    std::size_t stop = start;
    text.for_each_chunk(start, pos - start, [&](std::string_view chunk) {
        for (const char c : chunk) {
            if (c != ' ' && c != '\t') {
                stop = pos;  // вне ведущего отступа — обычное удаление символа
                return false;
            }
            if (column % step == 0) stop = offset;
            column += c == '\t' ? step - (column % step) : 1;
            ++offset;
        }
        return true;
    });
    return stop;
}

namespace {
TextRange whitespace_range(const TextSnapshot& text, std::size_t start, std::size_t end) {
    std::size_t pos = start;
    // Отступ короткий: читаем кусками, без копирования всей строки.
    text.for_each_chunk(start, end - start, [&](std::string_view chunk) {
        for (const char c : chunk) {
            if (c != ' ' && c != '\t') return false;
            ++pos;
        }
        return true;
    });
    return {start, pos};
}
}

TextRange leading_whitespace(const TextSnapshot& text, std::size_t line) {
    return whitespace_range(text, text.line_start(line), text.line_end(line));
}

TextRange leading_whitespace_to(const TextSnapshot& text, std::size_t pos) {
    pos = std::min(pos, text.size());
    return whitespace_range(text, line_start_at(text, pos), pos);
}

IndentStyle detect_indentation(const TextSnapshot& text, IndentStyle fallback, std::size_t max_lines) {
    // Алгоритм в духе VS Code: считаем строки с табами и с пробелами в начале, а для
    // пробелов — гистограмму положительных разниц отступа между соседними непустыми строками.
    std::size_t tab_lines = 0;
    std::size_t space_lines = 0;
    std::array<std::size_t, 9> deltas{};  // deltas[d] — сколько раз отступ вырос на d пробелов
    std::size_t prev_spaces = 0;

    const std::size_t lines = std::min(text.line_count(), max_lines);
    for (std::size_t i = 0; i < lines; ++i) {
        const TextRange ws = leading_whitespace(text, i);
        if (ws.end == text.line_end(i)) continue;  // пустая или пробельная строка — не показатель
        const std::string indent = text.substr(ws.start, ws.length());
        if (indent.empty()) {
            prev_spaces = 0;
            continue;
        }
        if (indent[0] == '\t') {
            ++tab_lines;
            continue;
        }
        if (indent.find('\t') != std::string::npos) continue;  // смешанный отступ — пропускаем
        ++space_lines;
        const std::size_t spaces = indent.size();
        if (spaces > prev_spaces && spaces - prev_spaces < deltas.size()) ++deltas[spaces - prev_spaces];
        prev_spaces = spaces;
    }

    if (tab_lines == 0 && space_lines == 0) return fallback;
    IndentStyle style = fallback;
    style.use_tabs = tab_lines > space_lines;
    if (!style.use_tabs) {
        // Самый частый шаг из 2..8 (1 — обычно выравнивание, а не отступ).
        std::size_t best = 0;
        for (std::size_t d = 2; d < deltas.size(); ++d)
            if (deltas[d] > deltas[best]) best = d;
        if (best != 0) style.width = static_cast<int>(best);
    }
    return style;
}

}  // namespace b3ed
