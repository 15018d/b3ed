// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "render/text/font.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <string>
#include <utility>

#include "platform/fs.hpp"

namespace b3ed::render {
namespace {

// Генератор id шрифтов (ключи кеша глифов) — глобальный по смыслу.
std::atomic<std::uint32_t> g_next_font_id{1};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

std::string ft_error(FT_Error err) {
    const char* s = FT_Error_String(err);
    return s ? s : std::format("FreeType error {}", err);
}

// 26.6 fixed point → float.
constexpr float from26_6(long v) noexcept { return static_cast<float>(v) / 64.0F; }

}  // namespace

struct Font::Impl {
    std::shared_ptr<const std::string> data;  // размеры шрифта используют одни неизменяемые байты
    int face_index = 0;
    FT_Library library = nullptr;
    FT_Face face = nullptr;
    hb_font_t* hb_font = nullptr;
    hb_buffer_t* hb_buffer = nullptr;
    std::uint32_t id = 0;
    float size = 0;
    FontMetrics metrics;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    ~Impl() {
        if (hb_buffer) hb_buffer_destroy(hb_buffer);
        if (hb_font) hb_font_destroy(hb_font);
        if (face) FT_Done_Face(face);
        if (library) FT_Done_FreeType(library);
    }
};

Font::Font(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
Font::Font(Font&&) noexcept = default;
Font& Font::operator=(Font&&) noexcept = default;
Font::~Font() = default;

std::uint32_t Font::id() const noexcept { return impl_->id; }
float Font::size() const noexcept { return impl_->size; }
const FontMetrics& Font::metrics() const noexcept { return impl_->metrics; }

Result<Font> Font::load(const std::filesystem::path& path, int face_index, float size_px) {
    auto bytes = fs::read_file(path);
    if (!bytes) return bytes.error();
    auto result = from_bytes(std::move(*bytes), face_index, size_px);
    if (!result) return Error{result.error().code,
        std::format("cannot load font '{}': {}", fs::to_utf8(path), result.error().message),};
    return result;
}
Result<Font> Font::from_bytes(std::string bytes, int face_index, float size_px) {
    return from_source(std::make_shared<const std::string>(std::move(bytes)), face_index, size_px);
}
Result<Font> Font::resized(float size_px) const {
    return from_source(impl_->data, impl_->face_index, size_px);
}
Result<Font> Font::from_source(std::shared_ptr<const std::string> bytes, int face_index,
                               float size_px) {
    auto impl = std::make_unique<Impl>();
    impl->data = std::move(bytes);
    impl->face_index = face_index;
    impl->size = size_px;

    // Своя FT_Library на шрифт: шрифты независимы и могут жить в разных потоках позже.
    if (const FT_Error err = FT_Init_FreeType(&impl->library))
        return Error{err, "cannot initialize FreeType: " + ft_error(err)};
    if (const FT_Error err =
            FT_New_Memory_Face(impl->library, reinterpret_cast<const FT_Byte*>(impl->data->data()),
                               static_cast<FT_Long>(impl->data->size()), face_index, &impl->face))
        return Error{err, "cannot load font data: " + ft_error(err)};
    if (const FT_Error err = FT_Set_Char_Size(impl->face, 0, std::lround(size_px * 64.0F), 72, 72))
        return Error{err, "cannot set font size: " + ft_error(err)};

    // HarfBuzz поверх тех же байт (без копии: blob ссылается на impl->data).
    hb_blob_t* blob = hb_blob_create(impl->data->data(), static_cast<unsigned>(impl->data->size()),
                                     HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    hb_face_t* face = hb_face_create(blob, static_cast<unsigned>(face_index));
    hb_blob_destroy(blob);
    impl->hb_font = hb_font_create(face);
    hb_face_destroy(face);
    const int scale = static_cast<int>(std::lround(size_px * 64.0F));  // позиции в 1/64 пикселя
    hb_font_set_scale(impl->hb_font, scale, scale);
    impl->hb_buffer = hb_buffer_create();
    if (!hb_buffer_allocation_successful(impl->hb_buffer)) return Error{0, "out of memory"};

    hb_font_extents_t ext{};
    hb_font_get_h_extents(impl->hb_font, &ext);
    FontMetrics& m = impl->metrics;
    m.ascent = from26_6(ext.ascender);
    m.descent = -from26_6(ext.descender);
    m.line_height = std::ceil(std::max(m.ascent + m.descent + from26_6(ext.line_gap), size_px * 1.3F));
    hb_codepoint_t zero = 0;
    if (hb_font_get_nominal_glyph(impl->hb_font, '0', &zero))
        m.cell_width = from26_6(hb_font_get_glyph_h_advance(impl->hb_font, zero));
    if (m.cell_width <= 0) m.cell_width = size_px * 0.6F;

    impl->id = g_next_font_id.fetch_add(1, std::memory_order_relaxed);
    return Font(std::move(impl));
}

bool Font::has_glyph(char32_t cp) const noexcept {
    hb_codepoint_t glyph = 0;
    return hb_font_get_nominal_glyph(impl_->hb_font, cp, &glyph) != 0;
}

void Font::shape(std::string_view utf8, std::vector<ShapedGlyph>& out, bool* rtl) const {
    out.clear();
    if (rtl) *rtl = false;
    if (utf8.empty()) return;
    hb_buffer_t* buf = impl_->hb_buffer;
    hb_buffer_reset(buf);
    // Кластеры — байтовые смещения UTF-8 (ровно то, что нужно для курсора и выделений).
    hb_buffer_set_cluster_level(buf, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    hb_buffer_add_utf8(buf, utf8.data(), static_cast<int>(utf8.size()), 0, static_cast<int>(utf8.size()));
    hb_buffer_guess_segment_properties(buf);
    hb_shape(impl_->hb_font, buf, nullptr, 0);
    if (rtl) *rtl = hb_buffer_get_direction(buf) == HB_DIRECTION_RTL;

    unsigned n = 0;
    const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &n);
    const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &n);
    out.reserve(n);
    for (unsigned i = 0; i < n; ++i) {
        out.push_back({info[i].codepoint, info[i].cluster, from26_6(pos[i].x_advance),
                       from26_6(pos[i].x_offset), from26_6(pos[i].y_offset),});
    }
}

GlyphBitmap Font::rasterize(std::uint32_t glyph, int subpixel_bin, int maximum_dimension) const {
    FT_Face face = impl_->face;
    FT_Vector delta{static_cast<FT_Pos>(subpixel_bin * 64 / kSubpixelBins), 0};
    FT_Set_Transform(face, nullptr, &delta);
    GlyphBitmap out;
    if (FT_Load_Glyph(face, glyph, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) != 0) return out;
    if (maximum_dimension > 0 &&
        (from26_6(face->glyph->metrics.width) > static_cast<float>(maximum_dimension) ||
         from26_6(face->glyph->metrics.height) > static_cast<float>(maximum_dimension))) return out;
    if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) return out;

    const FT_Bitmap& bm = face->glyph->bitmap;
    if (maximum_dimension > 0 && (std::cmp_greater(bm.width, maximum_dimension) ||
                                  std::cmp_greater(bm.rows, maximum_dimension))) return {};
    out.width = static_cast<int>(bm.width);
    out.height = static_cast<int>(bm.rows);
    out.left = face->glyph->bitmap_left;
    out.top = face->glyph->bitmap_top;
    if (bm.pixel_mode != FT_PIXEL_MODE_GRAY || out.width == 0 || out.height == 0) {
        out.width = out.height = 0;  // пробел или нецветной формат, который пока не поддерживаем
        return out;
    }
    out.pixels.resize(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height));
    for (int y = 0; y < out.height; ++y) {
        const unsigned char* src = bm.buffer + (static_cast<std::ptrdiff_t>(y) * bm.pitch);
        std::copy_n(src, out.width, out.pixels.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width)));
    }
    return out;
}

}  // namespace b3ed::render
