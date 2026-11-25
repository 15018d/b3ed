// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Ограниченная MRU-история полей поиска. Переход к новым записям возвращает черновик;
// редактирование просматриваемой записи начинает новый обход, не теряя введённый текст.
#include <algorithm>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

#include "core/find_query.hpp"
#include "core/utf8.hpp"
namespace b3ed {
inline bool history_valid(const std::string& value) {
    return value.size() <= 4096 && utf8::is_valid(value);
}
inline bool history_valid(const FindQuery& value) {
    return !value.pattern.empty() && history_valid(value.pattern);
}
template <class T>
class RecentSearchInputs {
public:
    static constexpr std::size_t kLimit = 50;
    const std::vector<T>& entries() const noexcept { return entries_; }
    bool remember(const T& value) {
        reset();
        if (!history_valid(value) || (!entries_.empty() && entries_.front() == value)) return false;
        std::erase(entries_, value);
        entries_.insert(entries_.begin(), value);
        if (entries_.size() > kLimit) entries_.resize(kLimit);
        return true;
    }
    void restore(std::vector<T> values) {
        entries_.clear();
        reset();
        for (const auto& value : std::views::reverse(values)) (void)remember(value);
    }
    void clear() {
        entries_.clear();
        reset();
    }
    void reset() {
        index_.reset();
        draft_.reset();
        expected_.reset();
    }
    std::optional<T> step(int direction, const T& current) {
        if (expected_ && current != *expected_) reset();
        if (direction < 0) {
            if (entries_.empty()) return std::nullopt;
            if (!index_) {
                draft_ = current;
                index_ = 0;
            } else if (*index_ + 1 < entries_.size()) {
                ++*index_;
            } else {
                return std::nullopt;
            }
            expected_ = entries_[*index_];
            return expected_;
        }
        if (!index_) return std::nullopt;
        if (*index_ == 0) {
            auto result = draft_;
            reset();
            return result;
        }
        --*index_;
        expected_ = entries_[*index_];
        return expected_;
    }

private:
    std::vector<T> entries_;
    std::optional<std::size_t> index_;
    std::optional<T> draft_;
    std::optional<T> expected_;
};
struct SearchHistory {
    RecentSearchInputs<FindQuery> queries;
    RecentSearchInputs<std::string> replacements;
    RecentSearchInputs<std::string> locations;
};
}  // namespace b3ed
