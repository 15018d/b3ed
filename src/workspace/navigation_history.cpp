// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/navigation_history.hpp"

#include "core/utf8.hpp"
#include "workspace/file_ops.hpp"

namespace b3ed {

void NavigationPoint::remember_positions(const TextSnapshot& text) {
    positions.clear();
    positions.reserve(selections.size());
    for (const auto& selection : selections)
        positions.push_back(
            {position_of(text, selection.anchor), position_of(text, selection.head)});
}

void NavigationPoint::restore_positions(const TextSnapshot& text) {
    if (positions.empty()) {
        selections.clamp(text.size());
        return;
    }
    const auto offset = [&](TextPosition position) {
        auto result = offset_of(text, position);
        while (result > 0 && result < text.size() &&
               utf8::is_continuation(static_cast<unsigned char>(text.at(result))))
            --result;
        return result;
    };
    std::vector<Selection> restored;
    restored.reserve(positions.size());
    for (const auto& position : positions)
        restored.push_back(Selection::range(offset(position.anchor), offset(position.head)));
    selections = SelectionSet(std::move(restored), selections.primary_index());
    remember_positions(text);
}

bool same_navigation_place(const NavigationPoint& a, const NavigationPoint& b) {
    if (a.buffer != b.buffer || a.view != b.view || a.selections.size() != b.selections.size() ||
        a.selections.primary_index() != b.selections.primary_index())
        return false;
    for (std::size_t i = 0; i < a.selections.size(); ++i)
        if (a.selections[i].anchor != b.selections[i].anchor ||
            a.selections[i].head != b.selections[i].head)
            return false;
    return true;
}

void NavigationHistory::record(NavigationPoint from, NavigationPoint to) {
    if (same_navigation_place(from, to)) return;
    if (!points_.empty()) points_.resize(current_ + 1);
    if (!points_.empty() && points_.back().buffer == from.buffer &&
        points_.back().view == from.view)
        points_.back() = std::move(from);
    else
        points_.push_back(std::move(from));
    points_.push_back(std::move(to));
    if (points_.size() > kLimit)
        points_.erase(points_.begin(),
                      points_.begin() + static_cast<std::ptrdiff_t>(points_.size() - kLimit));
    current_ = points_.size() - 1;
}

std::optional<std::size_t> NavigationHistory::neighbor(bool forward) const {
    if (points_.empty()) return std::nullopt;
    if (forward) {
        if (current_ + 1 < points_.size()) return current_ + 1;
    } else if (current_ > 0) {
        return current_ - 1;
    }
    return std::nullopt;
}

void NavigationHistory::commit(std::size_t index, std::optional<NavigationPoint> departure,
                               NavigationPoint arrival) {
    if (index >= points_.size()) return;
    if (departure) points_[current_] = std::move(*departure);
    points_[index] = std::move(arrival);
    current_ = index;
}

void NavigationHistory::discard(std::size_t index) {
    if (index >= points_.size()) return;
    points_.erase(points_.begin() + static_cast<std::ptrdiff_t>(index));
    if (index < current_) --current_;
    if (current_ >= points_.size()) current_ = points_.empty() ? 0 : points_.size() - 1;
}

void NavigationHistory::clear() {
    points_.clear();
    current_ = 0;
}

void NavigationHistory::rebase(std::uint64_t buffer, std::span<const TextChange> changes,
                               const TextSnapshot& text) {
    for (auto& point : points_)
        if (point.buffer == buffer) {
            point.selections.map_through(changes);
            point.selections.clamp(text.size());
            point.remember_positions(text);
        }
}

void NavigationHistory::set_path(std::uint64_t buffer,
                                 const std::optional<std::filesystem::path>& path) {
    for (auto& point : points_)
        if (point.buffer == buffer) point.path = path;
}

void NavigationHistory::relocate(const std::filesystem::path& from,
                                 const std::filesystem::path& to) {
    for (auto& point : points_)
        if (point.path)
            if (auto moved = file_ops::relocated(*point.path, from, to))
                point.path = std::move(*moved);
}

void NavigationHistory::rebind(std::uint64_t old_buffer, std::uint64_t new_buffer,
                               const TextSnapshot& text) {
    for (auto& point : points_)
        if (point.buffer == old_buffer) {
            point.buffer = new_buffer;
            point.view = 0;
            point.restore_positions(text);
        }
}

}  // namespace b3ed
