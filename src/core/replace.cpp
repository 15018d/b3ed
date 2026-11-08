// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/replace.hpp"

#include <ranges>
#include <utility>

namespace b3ed {

std::vector<TextReplacement> plan_replace(const TextSnapshot& text, std::string_view needle,
                                          std::string_view replacement, const SearchOptions& options,
                                          TextRange range, std::size_t limit) {
    std::vector<TextReplacement> plan;
    if (limit == 0) return plan;
    for_each_match(text, needle, range, options, false, [&](TextRange m) {
        plan.push_back({m, std::string(replacement)});
        return plan.size() < limit;
    });
    return plan;
}

Result<std::vector<TextReplacement>> plan_regex_replace(const TextSnapshot& text, const Regex& regex,
                                                        std::string_view replacement, TextRange range,
                                                        std::size_t limit) {
    std::vector<TextReplacement> plan;
    if (limit == 0) return plan;
    Status expand_error;
    const Status st = for_each_regex_match(text, regex, range, [&](const RegexMatch& m) {
        auto expanded = m.expand(replacement);
        if (!expanded) {
            expand_error = expanded.error();
            return false;
        }
        plan.push_back({m.range(), std::move(*expanded)});
        return plan.size() < limit;
    });
    if (!st) return st.error();
    if (!expand_error) return expand_error.error();
    return plan;
}

Status apply_replacements(Document& doc, SelectionSet& sels, std::span<const TextReplacement> plan) {
    if (plan.empty()) return {};
    std::vector<TextEdit> edits;
    edits.reserve(plan.size());
    for (const TextReplacement& r : plan) edits.push_back({r.range.start, r.range.length(), r.text});

    // Выделения «после» вычисляем заранее: изменения в порядке применения — с конца.
    std::vector<TextChange> changes;
    changes.reserve(plan.size());
    for (const TextReplacement& r : std::views::reverse(plan))
        changes.push_back({r.range.start, r.range.length(), r.text.size()});
    SelectionSet after = sels;
    after.map_through(changes);

    if (auto st = doc.apply(edits, EditOptions{.selections_before = sels, .selections_after = after}); !st)
        return st;
    sels = std::move(after);
    return {};
}

}  // namespace b3ed
