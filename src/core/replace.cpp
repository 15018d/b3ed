// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/replace.hpp"

#include <ranges>
#include <utility>

namespace b3ed {

Result<std::vector<TextReplacement>> plan_replace(const TextSnapshot& text, std::string_view needle,
                                                  std::string_view replacement,
                                                  const SearchOptions& options, TextRange range,
                                                  std::size_t limit, const std::stop_token& stop,
                                                  std::size_t max_bytes) {
    std::vector<TextReplacement> plan;
    if (stop.stop_requested()) return Error{0, "Search cancelled"};
    if (limit == 0) return plan;
    std::size_t bytes = 0;
    bool exceeded = false;
    for_each_match(
        text, needle, range, options, false,
        [&](TextRange m) {
            if (replacement.size() > max_bytes - bytes) {
                exceeded = true;
                return false;
            }
            bytes += replacement.size();
            plan.push_back({m, std::string(replacement)});
            return plan.size() < limit;
        },
        stop);
    if (stop.stop_requested()) return Error{0, "Search cancelled"};
    if (exceeded) return Error{0, "Replacement text exceeds its size limit"};
    return plan;
}

Result<std::vector<TextReplacement>> plan_regex_replace(
    const TextSnapshot& text, const Regex& regex, std::string_view replacement, TextRange range,
    std::size_t limit, const std::stop_token& stop, std::size_t max_bytes, bool full_context) {
    std::vector<TextReplacement> plan;
    if (stop.stop_requested()) return Error{0, "Search cancelled"};
    if (limit == 0) return plan;
    Status expand_error;
    std::size_t bytes = 0;
    const Status st = for_each_regex_match(
        text, regex, range,
        [&](const RegexMatch& m) {
            auto expanded = m.expand(replacement, max_bytes - bytes);
            if (!expanded) {
                expand_error = expanded.error();
                return false;
            }
            bytes += expanded->size();
            plan.push_back({m.range(), std::move(*expanded)});
            return plan.size() < limit;
        },
        std::size_t{1} << 20U, stop, full_context);
    if (stop.stop_requested()) return Error{0, "Search cancelled"};
    if (!st) return st.error();
    if (!expand_error) return expand_error.error();
    return plan;
}

Status apply_selected_replacement(Document& doc, SelectionSet& sels, const TextReplacement& edit) {
    const auto primary = sels.primary_index();
    std::vector<Selection> mapped(sels.begin(), sels.end());
    mapped[primary] = Selection::caret(edit.range.end);
    SelectionSet after(std::move(mapped), primary);
    const TextChange change{edit.range.start, edit.range.length(), edit.text.size()};
    after.map_through(std::span(&change, 1));
    const TextEdit replacement_edit{edit.range.start, edit.range.length(), edit.text};
    if (const auto status = doc.apply(std::span(&replacement_edit, 1),
                                      {.selections_before = sels, .selections_after = after});
        !status)
        return status;
    sels = std::move(after);
    return {};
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
