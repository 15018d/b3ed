// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Неизменяемая маска значка: FreeType работает в загрузчике, UI только загружает
// готовые пиксели в атлас. Идентификатор шрифта уникален для каждой подготовки.
#include "render/text/font.hpp"

namespace b3ed::ui {
struct IconGlyphRaster {
    std::uint32_t resource = 0;
    std::uint32_t glyph = 0;
    float size_px = 0;
    render::GlyphBitmap bitmap;
};
}  // namespace b3ed::ui
