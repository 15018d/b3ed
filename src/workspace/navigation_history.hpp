// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// История явных переходов окна. Смещения следуют за правками открытого документа;
// пары строка/колонка позволяют восстановить место после закрытия файла. Модель
// не читает диск, не держит документы и не зависит от UI или LSP.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

#include "core/selection.hpp"
#include "core/text_position.hpp"

namespace b3ed {

struct NavigationSelection {
    TextPosition anchor;
    TextPosition head;
};

struct NavigationPoint {
    std::uint64_t buffer = 0;
    std::uint64_t view = 0;
    std::optional<std::filesystem::path> path;
    SelectionSet selections;
    std::vector<NavigationSelection> positions;
    float scroll_row = 0;
    float scroll_column = 0;

    void remember_positions(const TextSnapshot& text);
    void restore_positions(const TextSnapshot& text);
};

bool same_navigation_place(const NavigationPoint& a, const NavigationPoint& b);

class NavigationHistory {
public:
    static constexpr std::size_t kLimit = 200;

    void record(NavigationPoint from, NavigationPoint to);
    std::optional<std::size_t> neighbor(bool forward) const;
    const NavigationPoint& at(std::size_t index) const { return points_.at(index); }
    // Фиксируем движение только после успешного открытия адресата.
    void commit(std::size_t index, std::optional<NavigationPoint> departure,
                NavigationPoint arrival);
    void discard(std::size_t index);
    void clear();
    std::size_t size() const noexcept { return points_.size(); }
    void rebase(std::uint64_t buffer, std::span<const TextChange> changes,
                const TextSnapshot& text);
    void set_path(std::uint64_t buffer, const std::optional<std::filesystem::path>& path);
    void relocate(const std::filesystem::path& from, const std::filesystem::path& to);
    void rebind(std::uint64_t old_buffer, std::uint64_t new_buffer, const TextSnapshot& text);

private:
    std::vector<NavigationPoint> points_;
    std::size_t current_ = 0;
};

}  // namespace b3ed
