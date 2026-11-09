// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Дифф по строкам: какие строки текущего текста добавлены, изменены или удалены
// относительно исходного (версии в git) — для отметок в гаттере, перехода между
// изменениями и отката изменения.
//
// Алгоритм Майерса (минимальный дифф) после отсечения общего начала и конца. Число
// правок ограничено: при большем — один крупный кусок (дифф на огромных расхождениях
// не стоит задержки, а отметки «всё изменено» верны по смыслу).

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace b3ed {

struct LineChange {
    enum class Kind : std::uint8_t { kAdded, kModified, kDeleted };
    Kind kind = Kind::kModified;
    std::size_t line = 0;   // первая строка текущего текста (для kDeleted — строка после удалённых)
    std::size_t count = 0;  // строк в текущем тексте (kDeleted — 0)
    std::size_t base_line = 0;   // то же в исходном тексте
    std::size_t base_count = 0;  // (kAdded — 0)
    friend bool operator==(const LineChange&, const LineChange&) = default;
};

// Тексты — с '\n' между строками (последняя строка может не кончаться '\n').
std::vector<LineChange> diff_lines(std::string_view base, std::string_view current, std::size_t max_edits = 4000);

}  // namespace b3ed
