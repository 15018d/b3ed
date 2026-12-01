// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Выделения и мультикурсоры.
//
// Selection — диапазон между anchor (где выделение начато) и head (где курсор).
// Пустое выделение (anchor == head) — просто каретка. Позиции — байтовые смещения.
//
// SelectionSet — набор выделений документа в одном виде (View). Инварианты:
//  * всегда содержит хотя бы одно выделение;
//  * выделения отсортированы по началу и не пересекаются (normalize() склеивает);
//  * одно из них — основное (primary): за ним следит прокрутка, от него идёт
//    «добавить следующее вхождение» и т. п.

#include <cstddef>
#include <limits>
#include <span>
#include <vector>

#include "core/text_change.hpp"

namespace b3ed {

struct Selection {
    // «Желаемая колонка» для вертикального движения курсора. Её смысл (обычно
    // визуальная x-позиция) определяет слой отображения; ядро только переносит её.
    static constexpr std::size_t kNoGoal = std::numeric_limits<std::size_t>::max();

    std::size_t anchor = 0;
    std::size_t head = 0;
    std::size_t goal = kNoGoal;
    // На границе мягкого переноса head показывается в конце предыдущего ряда.
    // Вне такой границы флаг не влияет на геометрию; ядро не вычисляет переносы.
    bool row_end = false;

    static constexpr Selection caret(std::size_t pos) noexcept { return {pos, pos, kNoGoal}; }
    static constexpr Selection range(std::size_t anchor, std::size_t head) noexcept {
        return {anchor, head, kNoGoal};
    }

    constexpr std::size_t start() const noexcept { return anchor < head ? anchor : head; }
    constexpr std::size_t end() const noexcept { return anchor < head ? head : anchor; }
    constexpr std::size_t length() const noexcept { return end() - start(); }
    constexpr bool empty() const noexcept { return anchor == head; }
    constexpr bool reversed() const noexcept { return head < anchor; }

    friend constexpr bool operator==(const Selection&, const Selection&) = default;
};

// Куда сдвигается позиция, если ровно в неё вставили текст.
enum class Bias {
    Before,  // остаётся перед вставкой
    After,   // уходит за вставку
};

// Перенос позиции через одно изменение / последовательность изменений.
std::size_t map_offset(std::size_t pos, const TextChange& change, Bias bias) noexcept;
std::size_t map_offset(std::size_t pos, std::span<const TextChange> changes, Bias bias) noexcept;

class SelectionSet {
public:
    SelectionSet() : sels_{Selection::caret(0)} {}
    explicit SelectionSet(Selection s) : sels_{s} {}
    // primary — индекс во входном векторе; после нормализации указывает на то
    // выделение, в которое попало исходное основное.
    explicit SelectionSet(std::vector<Selection> sels, std::size_t primary = 0);

    std::span<const Selection> all() const noexcept { return sels_; }
    std::size_t size() const noexcept { return sels_.size(); }
    const Selection& operator[](std::size_t i) const noexcept { return sels_[i]; }
    auto begin() const noexcept { return sels_.begin(); }
    auto end() const noexcept { return sels_.end(); }

    const Selection& primary() const noexcept { return sels_[primary_]; }
    std::size_t primary_index() const noexcept { return primary_; }

    // Добавить выделение и сделать его основным.
    void add(Selection s);
    // Оставить только основное (Esc в режиме мультикурсора).
    void collapse_to_primary();
    // Ограничить позиции размером текста (после внешних изменений).
    void clamp(std::size_t text_size);

    // Перенести все позиции через изменения документа и нормализовать.
    void map_through(std::span<const TextChange> changes, Bias bias = Bias::After);

    friend bool operator==(const SelectionSet&, const SelectionSet&) = default;

private:
    void normalize();

    std::vector<Selection> sels_;
    std::size_t primary_ = 0;
};

}  // namespace b3ed
