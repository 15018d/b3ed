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

HistoryState History::record(Record r) {
    redo_.clear();
    const HistoryState state = next_state_++;

    if (!undo_.empty()) {
        Entry& top = undo_.back();
        const bool same_group = r.group != kNoUndoGroup && top.group == r.group;
        // state_after == current_ — защитная проверка: склеивать можно только с
        // записью, которая и привела к текущему состоянию.
        // Курсор перемещали между правками — значит, это уже новый шаг undo,
        // даже если слой команд не вызвал seal().
        const bool cursor_continues = !top.selections_after || !r.selections_before ||
                                      *top.selections_after == *r.selections_before;
        if (same_group && !top.sealed && top.state_after == current_ && cursor_continues &&
            r.now - top.last_edit <= merge_timeout_) {
            top.after = std::move(r.after);
            top.changes.insert(top.changes.end(), r.changes.begin(), r.changes.end());
            top.selections_after = std::move(r.selections_after);
            top.state_after = state;
            top.last_edit = r.now;
            current_ = state;
            return current_;
        }
    }

    undo_.push_back(Entry{std::move(r.before), std::move(r.after),
                          std::vector<TextChange>(r.changes.begin(), r.changes.end()),
                          std::move(r.selections_before), std::move(r.selections_after), current_,
                          state, r.group, r.now, false});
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
