// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once

#include <cstddef>

namespace b3ed {

// Одно изменение текста: [offset, offset + old_length) заменено на new_length байт.
// В списке изменений каждое следующее задано в координатах текста после предыдущих.
struct TextChange {
    std::size_t offset = 0;
    std::size_t old_length = 0;
    std::size_t new_length = 0;

    friend constexpr bool operator==(const TextChange&, const TextChange&) = default;
};

}  // namespace b3ed
