// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "render/text/glyph_cache.hpp"

#include <cmath>

namespace b3ed::render {
namespace {
constexpr int kPadding = 1;  // зазор между глифами: без «протекания» соседей при выборке
}  // namespace

void GlyphCache::reset() {
    entries_.clear();
    shelf_x_ = 0;
    shelf_y_ = Renderer::kAtlasReservedRows;
    shelf_h_ = 0;
    ++resets_;
}

bool GlyphCache::place(int w, int h, AtlasRect& out) {
    constexpr int size = Renderer::kAtlasSize;
    if (w + kPadding > size || h + kPadding > size) return false;
    if (shelf_x_ + w + kPadding > size) {  // полка закончилась — новая ниже
        shelf_y_ += shelf_h_;
        shelf_x_ = 0;
        shelf_h_ = 0;
    }
    if (shelf_y_ + h + kPadding > size) return false;
    out = {shelf_x_, shelf_y_, w, h};
    shelf_x_ += w + kPadding;
    shelf_h_ = std::max(shelf_h_, h + kPadding);
    return true;
}

const GlyphCache::Entry& GlyphCache::get(const Font& font, std::uint32_t glyph, int subpixel_bin) {
    const Key key{font.id(), glyph, static_cast<std::uint32_t>(subpixel_bin)};
    if (const auto it = entries_.find(key); it != entries_.end()) return it->second;

    return insert(key, font.rasterize(glyph, subpixel_bin));
}

const GlyphCache::Entry& GlyphCache::insert(const Key& key, const GlyphBitmap& bitmap) {
    Entry e{};
    e.left = bitmap.left;
    e.top = bitmap.top;
    if (bitmap.width > 0) {
        if (!place(bitmap.width, bitmap.height, e.rect)) {
            // Атлас полон: сбрасываем кеш. Глифы текущего кадра, уже отправленные в
            // пакет, ссылаются на старые места — поэтому сначала дорисуем их.
            renderer_->flush();
            reset();
            if (!place(bitmap.width, bitmap.height, e.rect)) e.rect = {};  // глиф больше атласа
        }
        if (e.rect.w > 0) renderer_->upload_mask(e.rect, bitmap.pixels);
    }
    return entries_.emplace(key, e).first->second;
}

void GlyphCache::draw_bitmap(std::uint32_t resource, std::uint32_t glyph, const GlyphBitmap& bitmap,
                              const Rect& destination, Color color) {
    const Key key{resource, glyph, 0};
    const auto it = entries_.find(key);
    const Entry& entry = it != entries_.end() ? it->second : insert(key, bitmap);
    if (entry.rect.w > 0) renderer_->draw_mask(destination, entry.rect, color);
}

void GlyphCache::draw_glyph(const Font& font, std::uint32_t glyph, float x, float baseline, float y_offset,
                            Color color) {
    float ix = std::floor(x);
    int bin = static_cast<int>(std::lround((x - ix) * Font::kSubpixelBins));
    if (bin == Font::kSubpixelBins) {  // округлилось до следующего пикселя
        bin = 0;
        ix += 1;
    }
    const Entry& e = get(font, glyph, bin);
    if (e.rect.w <= 0) return;
    const Rect dst{ix + static_cast<float>(e.left),
                   std::round(baseline) - std::round(y_offset) - static_cast<float>(e.top),
                   static_cast<float>(e.rect.w), static_cast<float>(e.rect.h)};
    renderer_->draw_mask(dst, e.rect, color);
}

void GlyphCache::draw(const Font& font, std::span<const ShapedGlyph> glyphs, float x, float baseline,
                      Color color) {
    float pen = x;
    for (const ShapedGlyph& g : glyphs) {
        draw_glyph(font, g.glyph, pen + g.x_offset, baseline, g.y_offset, color);
        pen += g.x_advance;
    }
}

void GlyphCache::draw_text(const Font& font, std::string_view utf8, float x, float baseline, Color color) {
    font.shape(utf8, scratch_);
    draw(font, scratch_, x, baseline, color);
}

}  // namespace b3ed::render
