// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Данные оформления диапазона: без UI, цветов RGB и ссылок на владельца.
#include "core/text_nav.hpp"
#include <cstdint>

namespace b3ed {
enum class DecorationStyle : std::uint8_t { Background, Underline };
enum class DecorationColor : std::uint8_t { Accent, Error, Warning, Info, Hint };
struct TextDecoration {
    TextRange range;
    DecorationStyle style = DecorationStyle::Background;
    DecorationColor color = DecorationColor::Accent;
    friend bool operator==(const TextDecoration&, const TextDecoration&) = default;
};
}  // namespace b3ed
