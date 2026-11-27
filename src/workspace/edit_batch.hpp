// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Общая проверка пакетных правок до первой мутации: версии, доступность, диапазоны,
// пересечения и повторные буферы (включая алиасы путей). Undo — по одному шагу на файл.

#include "core/replace.hpp"
#include "workspace/buffer.hpp"

namespace b3ed {

struct BufferEdit {
    Buffer* buffer = nullptr;
    std::uint64_t version = 0;
    std::vector<TextReplacement> replacements;
    SelectionSet selections;
};
inline constexpr int kDiskVerificationPending = -10;
Status apply_edit_batch(std::span<BufferEdit> batch);

}  // namespace b3ed
