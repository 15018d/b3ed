// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/comments.hpp"
#include <algorithm>
#include "core/indent.hpp"

namespace b3ed {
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
