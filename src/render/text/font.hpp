// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Шрифт: метрики, шейпинг (HarfBuzz) и растеризация глифов (FreeType).
//
// Файл шрифта читается в память один раз и разделяется FreeType и HarfBuzz.
// Шейпинг — собственными OpenType-функциями HarfBuzz (без хинтинга по горизонтали),
// растеризация — FreeType с лёгким (вертикальным) хинтингом: горизонтальные advance
// у обоих совпадают, раскладка не «плывёт» относительно растра.
//
// Экземпляр не потокобезопасен. Независимые экземпляры (со своими FT_Library)
// могут использоваться разными потоками, в том числе для фоновой подготовки иконок.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/result.hpp"

namespace b3ed::render {

// Результат шейпинга: позиции в пикселях относительно начала строки.
struct ShapedGlyph {
    std::uint32_t glyph = 0;    // индекс глифа в шрифте (0 — .notdef: символа нет в шрифте)
    std::uint32_t cluster = 0;  // байтовое смещение начала кластера в исходном тексте
    float x_advance = 0;
    float x_offset = 0;
    float y_offset = 0;  // вверх — положительное
};

// Растр глифа: покрытие 8 бит, строки сверху вниз.
struct GlyphBitmap {
    int width = 0;
    int height = 0;
    int left = 0;  // смещение левого края растра от позиции пера
    int top = 0;   // смещение верхнего края растра вверх от базовой линии
    std::vector<std::uint8_t> pixels;
};

struct FontMetrics {
    float ascent = 0;       // над базовой линией, пиксели
    float descent = 0;      // под базовой линией (положительное), пиксели
    float line_height = 0;  // рекомендуемая высота строки (округлена до пикселя)
    float cell_width = 0;   // advance символа '0' — ширина «ячейки» моноширинного текста
};

class Font {
public:
    // Количество субпиксельных позиций по X, для которых растеризуется глиф.
    static constexpr int kSubpixelBins = 4;

    static Result<Font> load(const std::filesystem::path& path, int face_index, float size_px);
    // Байты уже прочитаны (например, встроенный ресурс). Принимает владение;
    // не выполняет файловый I/O и не требует установленного системного шрифта.
    static Result<Font> from_bytes(std::string bytes, int face_index, float size_px);
    // Новый размер из тех же неизменяемых байтов, без файлового I/O.
    Result<Font> resized(float size_px) const;

    Font(Font&&) noexcept;
    Font& operator=(Font&&) noexcept;
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;
    ~Font();

    // Уникальный id шрифта (для ключей кеша глифов); новый при каждой загрузке.
    std::uint32_t id() const noexcept;
    float size() const noexcept;
    const FontMetrics& metrics() const noexcept;

    // Есть ли в шрифте глиф для кодовой точки.
    bool has_glyph(char32_t cp) const noexcept;

    // Шейпинг одной строки (без '\n'), с лигатурами и кернингом. Глифы — в визуальном
    // порядке (слева направо); для текста справа налево (иврит, арабский) кластеры в
    // out идут по убыванию, а *rtl (если передан) становится true.
    void shape(std::string_view utf8, std::vector<ShapedGlyph>& out, bool* rtl = nullptr) const;

    // Растр глифа со сдвигом по X на bin / kSubpixelBins пикселя.
    // maximum_dimension > 0 ограничивает размер маски до растеризации.
    GlyphBitmap rasterize(std::uint32_t glyph, int subpixel_bin, int maximum_dimension = 0) const;

    struct Impl;

private:
    static Result<Font> from_source(std::shared_ptr<const std::string> bytes, int face_index,
                                    float size_px);
    explicit Font(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

}  // namespace b3ed::render
