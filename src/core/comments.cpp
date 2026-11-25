// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/comments.hpp"
#include <algorithm>
#include "core/indent.hpp"

namespace b3ed {
Result<std::vector<TextReplacement>> plan_toggle_block_comments(const TextSnapshot& text,
    std::span<const TextRange> ranges, const BlockComment& delimiters) {
    if (delimiters.opening.empty() || delimiters.closing.empty()) return Error{0, "Block comments are not configured for this language"};
    std::vector<TextRange> normalized(ranges.begin(), ranges.end());
    std::ranges::sort(normalized, {}, &TextRange::start);
    std::vector<TextRange> merged;
    for (const auto range : normalized) {
        if (range.start > range.end || range.end > text.size()) return Error{0, "Invalid comment range"};
        if (!merged.empty() && range.start <= merged.back().end) merged.back().end = std::max(merged.back().end, range.end);
        else merged.push_back(range);
    }
    std::vector<TextReplacement> plan;
    for (auto range : merged) {
        // После оборачивания выделение остаётся на исходном содержимом.
        const auto opening = delimiters.opening + " ";
        const auto closing = " " + delimiters.closing;
        if (range.start >= opening.size() && closing.size() <= text.size() - range.end &&
            text.substr(range.start - opening.size(), opening.size()) == opening &&
            text.substr(range.end, closing.size()) == closing) {
            range.start -= opening.size(); range.end += closing.size();
        }
        const auto content = text.substr(range.start, range.length());
        std::string_view body(content);
        std::size_t left = 0;
        while (!body.empty() && (body.front() == ' ' || body.front() == '\t' || body.front() == '\n')) { ++left; body.remove_prefix(1); }
        while (!body.empty() && (body.back() == ' ' || body.back() == '\t' || body.back() == '\n')) body.remove_suffix(1);
        if (body.size() >= delimiters.opening.size() + delimiters.closing.size() &&
            body.starts_with(delimiters.opening) && body.ends_with(delimiters.closing)) {
            const auto start = range.start + left;
            const auto end = start + body.size();
            auto first_end = start + delimiters.opening.size();
            auto last_start = end - delimiters.closing.size();
            if (first_end < last_start && text.at(first_end) == ' ') ++first_end;
            if (last_start > first_end && text.at(last_start - 1) == ' ') --last_start;
            body.remove_prefix(delimiters.opening.size()); body.remove_suffix(delimiters.closing.size());
            if (body.find(delimiters.opening) != std::string_view::npos || body.find(delimiters.closing) != std::string_view::npos)
                return Error{0, "Select a single complete block comment to uncomment"};
            plan.push_back({{start, first_end}, {}}); plan.push_back({{last_start, end}, {}});
        } else {
            if (content.find(delimiters.opening) != std::string::npos || content.find(delimiters.closing) != std::string::npos ||
                (delimiters.opening == "<!--" && content.find("--") != std::string::npos))
                return Error{0, "Selection contains comment delimiters or an invalid XML comment sequence"};
            if (range.empty()) {
                plan.push_back({range, delimiters.opening + "  " + delimiters.closing});
            } else {
                plan.push_back({{range.start, range.start}, delimiters.opening + " "});
                plan.push_back({{range.end, range.end}, " " + delimiters.closing});
            }
        }
    }
    return plan;
}
std::vector<TextReplacement> plan_toggle_line_comments(const TextSnapshot& text,
                                                       std::span<const std::size_t> lines,
                                                       std::string_view prefix) {
    if (prefix.empty()) return {};
    struct Line {
        std::size_t position;
        std::size_t end;
        bool blank;
    };
    std::vector<Line> selected;
    selected.reserve(lines.size());
    bool has_content = false;
    bool all_commented = true;
    for (const auto line : lines) {
        const auto position = leading_whitespace(text, line).end;
        const auto end = text.line_end(line);
        const bool blank = position == end;
        const bool commented = !blank && text.substr(position, std::min(prefix.size(), end - position)) == prefix;
        if (!blank) { has_content = true; all_commented = all_commented && commented; }
        selected.push_back({position, end, blank});
    }
    std::vector<TextReplacement> plan;
    plan.reserve(selected.size());
    for (const auto& line : selected) {
        if (has_content && line.blank) continue;
        if (has_content && all_commented) {
            auto end = line.position + prefix.size();
            if (end < line.end && text.at(end) == ' ') ++end;
            plan.push_back({{line.position, end}, {}});
        } else {
            plan.push_back({{line.position, line.position}, std::string(prefix) + " "});
        }
    }
    return plan;
}
}  // namespace b3ed
