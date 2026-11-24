// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "core/markdown_edit.hpp"

#include <algorithm>
#include <charconv>
namespace b3ed {
namespace {
bool space(char c) {
    return c == ' ' || c == '\t';
}
std::string_view trim_start(std::string_view value) {
    while (!value.empty() && space(value.front())) value.remove_prefix(1);
    return value;
}
}  // namespace
std::optional<MarkdownPrefix> markdown_prefix(std::string_view line) {
    MarkdownPrefix result;
    while (result.indent < line.size() && space(line[result.indent])) ++result.indent;
    auto at = result.indent;
    if (at >= line.size()) return std::nullopt;
    const auto marker = at;
    if (line[at] == '-' || line[at] == '+' || line[at] == '*') {
        ++at;
        result.continuation = line.substr(0, at);
    } else {
        while (at < line.size() && line[at] >= '0' && line[at] <= '9') ++at;
        if (at == marker || at - marker > 9 || at >= line.size() ||
            (line[at] != '.' && line[at] != ')'))
            return std::nullopt;
        std::uint32_t number = 0;
        const auto converted = std::from_chars(line.data() + marker, line.data() + at, number);
        if (converted.ec != std::errc{}) return std::nullopt;
        result.continuation = std::string(line.substr(0, marker)) +
                              std::to_string(number < 999999999 ? number + 1 : number) + line[at];
        ++at;
    }
    if (at >= line.size() || !space(line[at])) return std::nullopt;
    while (at < line.size() && space(line[at])) ++at;
    result.continuation += ' ';
    if (at + 3 <= line.size() && line[at] == '[' && line[at + 2] == ']' &&
        (line[at + 1] == ' ' || line[at + 1] == 'x' || line[at + 1] == 'X') &&
        (at + 3 == line.size() || space(line[at + 3]))) {
        result.checkbox = at + 1;
        at += 3;
        while (at < line.size() && space(line[at])) ++at;
        result.continuation += "[ ] ";
    }
    result.finish = at;
    return result;
}
bool markdown_prose_at(const TextSnapshot& text, std::size_t line) {
    // При неизвестном далёком контексте Enter сохраняет обычный отступ.
    if (line > 8192 || text.line_start(line) > std::size_t{1} * 1024 * 1024) return false;
    char fence = 0;
    std::size_t width = 0;
    bool list_context = false;
    const auto indented = [](std::string_view value, std::string_view trimmed) {
        const auto bytes = value.size() - trimmed.size();
        return bytes >= 4 || value.substr(0, bytes).find('\t') != std::string_view::npos;
    };
    for (std::size_t i = 0; i < line; ++i) {
        const auto start = text.line_start(i);
        const auto size = text.line_end(i) - start;
        if (size > 16384) return false;
        const auto storage = text.substr(start, size);
        const auto value = trim_start(storage);
        if (value.empty()) continue;
        const auto mark = value.front();
        const auto count = value.find_first_not_of(mark);
        const auto length = count == std::string_view::npos ? value.size() : count;
        const bool marker =
            !indented(storage, value) && (mark == '`' || mark == '~') && length >= 3;
        if (fence != 0) {
            if (marker && mark == fence && length >= width &&
                trim_start(value.substr(length)).empty())
                fence = 0;
            continue;
        }
        if (marker) {
            fence = mark;
            width = length;
            continue;
        }
        if (markdown_prefix(storage) && (!indented(storage, value) || list_context))
            list_context = true;
        else if (!indented(storage, value))
            list_context = false;
    }
    const auto start = text.line_start(line);
    const auto current =
        text.substr(start, std::min(std::size_t{16384}, text.line_end(line) - start));
    return fence == 0 && (!indented(current, trim_start(current)) || list_context);
}
std::optional<MarkdownBreak> markdown_break(const TextSnapshot& text, std::size_t caret) {
    const auto line = text.line_of_offset(caret);
    const auto start = text.line_start(line);
    const auto end = text.line_end(line);
    if (end - start > 16384) return std::nullopt;
    const auto value = text.substr(start, end - start);
    const auto prefix = markdown_prefix(value);
    if (!prefix || caret < start + prefix->finish || !markdown_prose_at(text, line))
        return std::nullopt;
    if (trim_start(std::string_view(value).substr(prefix->finish)).empty())
        return MarkdownBreak{start, end, {}};
    return MarkdownBreak{caret, caret, "\n" + prefix->continuation};
}
}  // namespace b3ed
