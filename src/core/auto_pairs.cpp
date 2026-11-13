// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/auto_pairs.hpp"

#include <algorithm>

namespace b3ed {

char closing_bracket(char opening) noexcept {
    switch (opening) {
        case '(': return ')';
        case '[': return ']';
        case '{': return '}';
        default: return '\0';
    }
}

const AutoPair* AutoPairs::at_closer(std::size_t pos) const {
    const auto it = std::ranges::lower_bound(pairs_, pos, {}, &AutoPair::close);
    return it != pairs_.end() && it->close == pos ? &*it : nullptr;
}

void AutoPairs::edit(std::span<const TextChange> changes, std::span<const AutoPair> added,
                     HistoryState state) {
    if (pairs_.empty() && added.empty()) return;
    for (const auto& change : changes) {
        const auto deleted = [&](std::size_t pos) {
            return pos >= change.offset && pos - change.offset < change.old_length;
        };
        std::erase_if(pairs_, [&](const AutoPair& pair) { return deleted(pair.open) || deleted(pair.close); });
        for (auto& pair : pairs_) {
            pair.open = map_offset(pair.open, change, Bias::After);
            pair.close = map_offset(pair.close, change, Bias::After);
        }
    }
    if (can_add(added.size())) pairs_.insert(pairs_.end(), added.begin(), added.end());
    std::ranges::sort(pairs_, {}, &AutoPair::close);
    const auto duplicates = std::ranges::unique(pairs_);
    pairs_.erase(duplicates.begin(), duplicates.end());
    remember(state);
}

void AutoPairs::restore(HistoryState state) {
    const auto found = states_.find(state);
    pairs_ = found != states_.end() ? found->second : std::vector<AutoPair>{};
}

void AutoPairs::remember(HistoryState state) {
    if (pairs_.empty()) return;
    auto& saved = states_[state];
    history_pairs_ -= saved.size();
    saved = pairs_;
    history_pairs_ += saved.size();
    while (states_.size() > kMaxStates || history_pairs_ > kMaxHistoryPairs) {
        history_pairs_ -= states_.begin()->second.size();
        states_.erase(states_.begin());
    }
}

}  // namespace b3ed
