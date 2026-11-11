// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Кеш растров глифов в атласе рендерера и отрисовка шейпленного текста.
//
// Ключ — (шрифт, глиф, субпиксельная позиция). Упаковка — «полками»: глифы одной
// высоты ложатся в ряд, новая полка открывается под предыдущей. Когда атлас
// заполняется, кеш сбрасывается целиком (дёшево: видимый текст перерастеризуется
// за кадр) — это проще и надёжнее LRU для атласа на 4 млн текселей.

#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "render/renderer.hpp"
#include "render/text/font.hpp"

namespace b3ed::render {

class GlyphCache {
public:
    struct Entry {
        AtlasRect rect;  // пустой (w == 0) — у глифа нет растра (пробел)
        int left = 0;
        int top = 0;
    };

    explicit GlyphCache(Renderer& renderer) noexcept : renderer_(&renderer) {}

    const Entry& get(const Font& font, std::uint32_t glyph, int subpixel_bin);

    // Нарисовать шейпленную строку: x — начало строки, baseline — базовая линия.
    void draw(const Font& font, std::span<const ShapedGlyph> glyphs, float x, float baseline, Color color);

    // Один глиф: x — позиция пера (дробная), baseline — базовая линия, y_offset — вверх.
    void draw_glyph(const Font& font, std::uint32_t glyph, float x, float baseline, float y_offset, Color color);

    // Шейпинг + отрисовка (для простых надписей).
    void draw_text(const Font& font, std::string_view utf8, float x, float baseline, Color color);

    // Маска, подготовленная в фоне: без FreeType/HarfBuzz в UI-потоке.
    // resource имеет тот же уникальный источник id, что Font::id().
    void draw_bitmap(std::uint32_t resource, std::uint32_t glyph, const GlyphBitmap& bitmap,
                     const Rect& destination, Color color);

    std::size_t size() const noexcept { return entries_.size(); }
    std::size_t resets() const noexcept { return resets_; }

private:
    struct Key {
        std::uint32_t font;
        std::uint32_t glyph;
        std::uint32_t bin;
        friend bool operator==(const Key&, const Key&) = default;
    };
    struct KeyHash {
        std::size_t operator()(const Key& k) const noexcept {
            std::uint64_t h = (std::uint64_t{k.font} << 40) ^ (std::uint64_t{k.glyph} << 8) ^ k.bin;
            h ^= h >> 33;
            h *= 0xFF51AFD7ED558CCDULL;
            h ^= h >> 33;
            return static_cast<std::size_t>(h);
        }
    };

    bool place(int w, int h, AtlasRect& out);
    void reset();

    Renderer* renderer_;
    const Entry& insert(const Key& key, const GlyphBitmap& bitmap);
    std::unordered_map<Key, Entry, KeyHash> entries_;
    int shelf_x_ = 0;
    int shelf_y_ = Renderer::kAtlasReservedRows;
    int shelf_h_ = 0;
    std::size_t resets_ = 0;
    std::vector<ShapedGlyph> scratch_;
};

}  // namespace b3ed::render
