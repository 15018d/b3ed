// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Зафиксированные области поиска в координатах документа. Пустые границы сохраняются
// после удаления, чтобы Undo мог расширить их обратно; пусто не означает весь документ.
#include "core/selection.hpp"
#include "core/text_nav.hpp"
namespace b3ed {
class FindScope {
public:
    FindScope() = default;
    explicit FindScope(std::vector<TextRange> ranges);
    static FindScope from_selections(const SelectionSet& selections);
    void map(std::span<const TextChange> changes);
    const std::vector<TextRange>& ranges() const noexcept { return ranges_; }
    bool has_text() const noexcept;

private:
    void normalize();
    std::vector<TextRange> ranges_;
};
}  // namespace b3ed
