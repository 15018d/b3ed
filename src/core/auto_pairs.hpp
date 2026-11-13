// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Временные метки автоматически вставленных скобок. Общие для документа и всех
// видов; переносятся через правки, восстанавливаются при Undo/Redo. Текст и история
// не зависят от меток: при исчерпании ограниченного кеша скобки остаются обычным текстом.

#include <cstddef>
#include <map>
#include <span>
#include <vector>

#include "core/history.hpp"

namespace b3ed {

char closing_bracket(char opening) noexcept;

struct AutoPair {
    std::size_t open = 0;
    std::size_t close = 0;
    friend bool operator==(const AutoPair&, const AutoPair&) = default;
};

class AutoPairs {
public:
    static constexpr std::size_t kMaxPairs = 4096;
    static constexpr std::size_t kMaxStates = 256;
    static constexpr std::size_t kMaxHistoryPairs = 16384;

    std::span<const AutoPair> all() const noexcept { return pairs_; }
    bool can_add(std::size_t count) const noexcept { return count <= kMaxPairs - pairs_.size(); }
    const AutoPair* at_closer(std::size_t pos) const;
    void edit(std::span<const TextChange> changes, std::span<const AutoPair> added, HistoryState state);
    void restore(HistoryState state);

private:
    void remember(HistoryState state);
    std::vector<AutoPair> pairs_;
    std::map<HistoryState, std::vector<AutoPair>> states_;
    std::size_t history_pairs_ = 0;
};

}  // namespace b3ed
