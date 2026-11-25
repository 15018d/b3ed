// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "core/find_scope.hpp"

#include <algorithm>
namespace b3ed {
FindScope::FindScope(std::vector<TextRange> ranges) : ranges_(std::move(ranges)) {
    normalize();
}
FindScope FindScope::from_selections(const SelectionSet& selections) {
    std::vector<TextRange> ranges;
    for (const auto& s : selections)
        if (!s.empty()) ranges.push_back({s.start(), s.end()});
    return FindScope(std::move(ranges));
}
void FindScope::normalize() {
    std::erase_if(ranges_, [](const auto& r) { return r.start > r.end; });
    std::ranges::sort(ranges_, {}, &TextRange::start);
    std::vector<TextRange> merged;
    for (const auto& r : ranges_) {
        if (!merged.empty() && r.start <= merged.back().end)
            merged.back().end = std::max(merged.back().end, r.end);
        else
            merged.push_back(r);
    }
    ranges_ = std::move(merged);
}
void FindScope::map(std::span<const TextChange> changes) {
    for (const auto& change : changes) {
        for (auto& r : ranges_) {
            // Правка, пришедшая снаружи области, не включает в поиск свой новый текст.
            const auto start_bias = change.offset < r.start ? Bias::After : Bias::Before;
            const auto end_bias =
                change.offset + change.old_length > r.end ? Bias::Before : Bias::After;
            const auto start = map_offset(r.start, change, start_bias);
            const auto end = map_offset(r.end, change, end_bias);
            r = {start, std::max(start, end)};
        }
    }
    normalize();
}
bool FindScope::has_text() const noexcept {
    return std::ranges::any_of(ranges_, [](const auto& r) { return !r.empty(); });
}
}  // namespace b3ed
