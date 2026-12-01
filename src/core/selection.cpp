// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/selection.hpp"

#include <algorithm>
#include <utility>

namespace b3ed {

std::size_t map_offset(std::size_t pos, const TextChange& c, Bias bias) noexcept {
    if (pos < c.offset) return pos;
    if (pos == c.offset) {
        // Чистая вставка в позицию — решает bias; начало заменяемого диапазона остаётся на месте.
        return c.old_length == 0 && bias == Bias::After ? c.offset + c.new_length : c.offset;
    }
    if (pos < c.offset + c.old_length) {  // строго внутри заменённого диапазона
        return bias == Bias::After ? c.offset + c.new_length : c.offset;
    }
    return pos - c.old_length + c.new_length;
}

std::size_t map_offset(std::size_t pos, std::span<const TextChange> changes, Bias bias) noexcept {
    for (const TextChange& c : changes) pos = map_offset(pos, c, bias);
    return pos;
}

SelectionSet::SelectionSet(std::vector<Selection> sels, std::size_t primary)
    : sels_(std::move(sels)), primary_(primary) {
    if (sels_.empty()) {
        sels_.push_back(Selection::caret(0));
        primary_ = 0;
    }
    primary_ = std::min(primary_, sels_.size() - 1);
    normalize();
}

void SelectionSet::add(Selection s) {
    sels_.push_back(s);
    primary_ = sels_.size() - 1;
    normalize();
}

void SelectionSet::collapse_to_primary() {
    const Selection p = sels_[primary_];
    sels_.assign(1, p);
    primary_ = 0;
}

void SelectionSet::clamp(std::size_t text_size) {
    for (Selection& s : sels_) {
        if (s.head > text_size) s.row_end = false;
        s.anchor = std::min(s.anchor, text_size);
        s.head = std::min(s.head, text_size);
    }
    normalize();
}

void SelectionSet::map_through(std::span<const TextChange> changes, Bias bias) {
    if (changes.empty()) return;
    for (Selection& s : sels_) {
        s.row_end = false;
        if (s.empty()) {
            s.anchor = s.head = map_offset(s.head, changes, bias);
            continue;
        }
        // Непустое выделение не «растёт» от вставок на своих границах.
        const bool rev = s.reversed();
        const std::size_t start = map_offset(s.start(), changes, Bias::After);
        const std::size_t end = std::max(start, map_offset(s.end(), changes, Bias::Before));
        s.anchor = rev ? end : start;
        s.head = rev ? start : end;
    }
    normalize();
}

void SelectionSet::normalize() {
    struct Item {
        Selection sel;
        bool is_primary;
    };
    std::vector<Item> items;
    items.reserve(sels_.size());
    for (std::size_t i = 0; i < sels_.size(); ++i) items.push_back({sels_[i], i == primary_});
    std::ranges::stable_sort(items, [](const Item& a, const Item& b) {
        return a.sel.start() != b.sel.start() ? a.sel.start() < b.sel.start()
                                              : a.sel.end() < b.sel.end();
    });

    std::vector<Selection> out;
    out.reserve(items.size());
    std::size_t new_primary = 0;

    // Текущая склейка: границы, «главная» часть (задаёт направление и goal), есть ли в ней primary.
    std::size_t start = items[0].sel.start();
    std::size_t end = items[0].sel.end();
    Selection lead = items[0].sel;
    bool has_primary = items[0].is_primary;

    const auto flush = [&] {
        if (has_primary) new_primary = out.size();
        Selection s = lead;
        s.anchor = lead.reversed() ? end : start;
        s.head = lead.reversed() ? start : end;
        if (s.head != lead.head) s.row_end = false;
        out.push_back(s);
    };

    for (std::size_t i = 1; i < items.size(); ++i) {
        const Selection& s = items[i].sel;
        const bool cur_empty = start == end;
        // Пересекаются, либо соприкасаются и одно из них — каретка.
        const bool merge = s.start() < end || (s.start() == end && (cur_empty || s.empty()));
        if (merge) {
            end = std::max(end, s.end());
            if (items[i].is_primary) {
                lead = s;
                has_primary = true;
            }
            continue;
        }
        flush();
        start = s.start();
        end = s.end();
        lead = s;
        has_primary = items[i].is_primary;
    }
    flush();

    sels_ = std::move(out);
    primary_ = new_primary;
}

}  // namespace b3ed
