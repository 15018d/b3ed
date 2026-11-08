// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// История правок (undo/redo).
//
// Запись истории хранит снапшоты текста до и после правки. Благодаря
// персистентному PieceTree они почти ничего не стоят (общие узлы), а отмена —
// это restore(before) за O(1), без вычисления обратных правок.
// Список TextChange нужен подписчикам (подсветка, LSP, курсоры), чтобы узнать,
// какие диапазоны изменились.
//
// Группировка: подряд идущие записи с одинаковым ненулевым ключом группы,
// пришедшие не позже таймаута, склеиваются в одну (набор слова → один undo).
// Границы групп, зависящие от курсора, ставит слой команд через seal().
//
// История линейная: новая правка после undo отбрасывает redo-ветку.
// TODO(фаза 1+): дерево истории, сохранение выделений в записи.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <vector>

#include "core/piece_tree.hpp"

namespace b3ed {

// Одно изменение: [offset, offset + old_length) заменено на new_length байт.
// В списке изменений каждое следующее задано в координатах текста после предыдущих.
struct TextChange {
    std::size_t offset = 0;
    std::size_t old_length = 0;
    std::size_t new_length = 0;

    friend constexpr bool operator==(const TextChange&, const TextChange&) = default;
};

// Ключ группировки undo. 0 — никогда не склеивать.
using UndoGroup = std::uint32_t;
inline constexpr UndoGroup kNoUndoGroup = 0;

// Идентификатор состояния текста в истории (для отслеживания «изменён/сохранён»).
using HistoryState = std::uint64_t;

class History {
public:
    using Clock = std::chrono::steady_clock;

    struct Entry {
        TextSnapshot before;
        TextSnapshot after;
        std::vector<TextChange> changes;
        HistoryState state_before = 0;
        HistoryState state_after = 0;
        UndoGroup group = kNoUndoGroup;
        Clock::time_point last_edit;
        bool sealed = false;
    };

    explicit History(std::size_t max_entries = 10'000,
                     Clock::duration merge_timeout = std::chrono::seconds(1));

    // Записать правку. Отбрасывает redo-ветку. Возвращает новое текущее состояние.
    HistoryState record(TextSnapshot before, TextSnapshot after, std::span<const TextChange> changes,
                        UndoGroup group, Clock::time_point now);

    // Запретить склеивание следующей правки с последней записью.
    void seal() noexcept;

    bool can_undo() const noexcept { return !undo_.empty(); }
    bool can_redo() const noexcept { return !redo_.empty(); }

    // Перемещают запись между стеками и возвращают её (nullptr, если нечего).
    // Указатель действителен до следующей мутации History.
    const Entry* undo();
    const Entry* redo();

    HistoryState current_state() const noexcept { return current_; }

    void clear();
    std::size_t undo_size() const noexcept { return undo_.size(); }
    std::size_t redo_size() const noexcept { return redo_.size(); }

private:
    std::deque<Entry> undo_;  // back() — последняя правка
    std::vector<Entry> redo_;  // back() — следующая для redo
    std::size_t max_entries_;
    Clock::duration merge_timeout_;
    HistoryState current_ = 0;
    HistoryState next_state_ = 1;
};

// Обратные изменения: применённые по порядку к тексту после правки, они
// описывают переход обратно к тексту до неё.
std::vector<TextChange> inverse_changes(std::span<const TextChange> changes);

}  // namespace b3ed
