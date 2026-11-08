// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/history.hpp"

#include <ranges>
#include <utility>

#include "core/assert.hpp"

namespace b3ed {

History::History(std::size_t max_entries, Clock::duration merge_timeout)
    : max_entries_(max_entries), merge_timeout_(merge_timeout) {
    B3ED_VERIFY(max_entries_ > 0);
}

HistoryState History::record(TextSnapshot before, TextSnapshot after,
                             std::span<const TextChange> changes, UndoGroup group,
                             Clock::time_point now) {
    redo_.clear();
    const HistoryState state = next_state_++;

    if (!undo_.empty()) {
        Entry& top = undo_.back();
        const bool same_group = group != kNoUndoGroup && top.group == group;
        // state_after == current_ — защитная проверка: склеивать можно только с
        // записью, которая и привела к текущему состоянию.
        if (same_group && !top.sealed && top.state_after == current_ &&
            now - top.last_edit <= merge_timeout_) {
            top.after = std::move(after);
            top.changes.insert(top.changes.end(), changes.begin(), changes.end());
            top.state_after = state;
            top.last_edit = now;
            current_ = state;
            return current_;
        }
    }

    undo_.push_back(Entry{std::move(before), std::move(after),
                          std::vector<TextChange>(changes.begin(), changes.end()), current_, state,
                          group, now, false});
    if (undo_.size() > max_entries_) undo_.pop_front();
    current_ = state;
    return current_;
}

void History::seal() noexcept {
    if (!undo_.empty()) undo_.back().sealed = true;
}

const History::Entry* History::undo() {
    if (undo_.empty()) return nullptr;
    Entry e = std::move(undo_.back());
    undo_.pop_back();
    e.sealed = true;
    current_ = e.state_before;
    redo_.push_back(std::move(e));
    // Новая правка после undo — всегда новая запись, а не продолжение предыдущей.
    seal();
    return &redo_.back();
}

const History::Entry* History::redo() {
    if (redo_.empty()) return nullptr;
    Entry e = std::move(redo_.back());
    redo_.pop_back();
    current_ = e.state_after;
    undo_.push_back(std::move(e));
    return &undo_.back();
}

void History::clear() {
    undo_.clear();
    redo_.clear();
}

std::vector<TextChange> inverse_changes(std::span<const TextChange> changes) {
    std::vector<TextChange> inv;
    inv.reserve(changes.size());
    for (const TextChange& c : std::views::reverse(changes))
        inv.push_back({c.offset, c.new_length, c.old_length});
    return inv;
}

}  // namespace b3ed
