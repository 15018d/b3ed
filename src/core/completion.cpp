// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "core/completion.hpp"
#include "core/selection.hpp"
#include "core/snippet_session.hpp"
#include <algorithm>
namespace b3ed::completion {
bool is_word_byte(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return u >= 0x80 || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') ||
           (u >= '0' && u <= '9') || u == '_' || u == '$';
}

Snippet expand_snippet(std::string_view snippet) {
    const auto expanded = expand_snippet_text(snippet, {}, {.line_indent = {}, .indent = {.use_tabs = true}});
    if (!expanded) return {};
    Snippet result;
    result.text = expanded->text;
    const auto first = snippet_initial_selection(*expanded, 0);
    if (first.start() != result.text.size() || !first.empty()) result.placeholder = std::pair{first.start(), first.end()};
    return result;
}

void rebase_completion(CompletionList& list, std::span<const TextChange> changes) {
    for (CompletionItem& item : list.items) {
        if (item.edit_start) item.edit_start = map_offset(*item.edit_start, changes, Bias::Before);
        if (item.edit_end) item.edit_end = map_offset(*item.edit_end, changes, Bias::After);
        for (CompletionItem::Edit& edit : item.additional) {
            edit.start = map_offset(edit.start, changes, Bias::After);
            edit.end = map_offset(edit.end, changes, Bias::After);
        }
    }
}

std::vector<RankedItem> rank_completion(const std::vector<CompletionItem>& items,
                                        std::string_view prefix) {
    struct Scored {
        RankedItem item;
        int score;
    };
    std::vector<Scored> scored;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const CompletionItem& it = items[i];
        if (prefix.empty()) {
            scored.push_back({{i, {}}, 0});
            continue;
        }
        if (!fuzzy_may_match(prefix, it.filter)) continue;
        const auto m = fuzzy_match(prefix, it.filter);
        if (!m) continue;
        // Подсветка — по label (filterText может отличаться).
        FuzzyMatch shown =
            it.filter == it.label ? *m : fuzzy_match(prefix, it.label).value_or(FuzzyMatch{});
        int score = m->score;
        if (it.filter.starts_with(prefix)) score += 1000;  // точное начало (с регистром) — первым
        scored.push_back({{i, std::move(shown)}, score});
    }
    std::ranges::stable_sort(scored, [&](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        return items[a.item.index].sort < items[b.item.index].sort;
    });
    std::vector<RankedItem> out;
    out.reserve(scored.size());
    for (Scored& s : scored) out.push_back(std::move(s.item));
    return out;
}

}
