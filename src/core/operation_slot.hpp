// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Слот ограниченной фоновой работы: последняя копия освобождает место в квоте.
// Счётчик должен пережить все слоты; владелец задачи и работник могут держать их вместе.
#include <atomic>
#include <cstddef>
#include <memory>

namespace b3ed {
using OperationSlot = std::shared_ptr<const std::atomic<std::size_t>>;

inline OperationSlot acquire_operation_slot(std::atomic<std::size_t>& active, std::size_t limit) {
    if (active.fetch_add(1) >= limit) { --active; return {}; }
    // shared_ptr вызывает deleter и при ошибке выделения своего управляющего блока.
    return {&active, [](std::atomic<std::size_t>* count) { --*count; }};
}
}  // namespace b3ed
