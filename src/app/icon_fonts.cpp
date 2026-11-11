// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/icon_fonts.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <format>

#include "core/utf8.hpp"
#include "platform/fs.hpp"
#include "ui/icon_glyph.hpp"
#include "plugins/manifest.hpp"

namespace b3ed::app {
namespace {
constexpr std::size_t kMaxFontBytes = std::size_t{8} << 20U;
constexpr std::size_t kMaxTotalFontBytes = std::size_t{32} << 20U;
constexpr std::size_t kMaxMasks = std::size_t{16} << 20U;

Result<std::string> read_font(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error))
        return Error{0, "Icon font is not a regular file: " + fs::to_utf8(path)};
    const auto size = std::filesystem::file_size(path, error);
    if (error || size == 0 || size > kMaxFontBytes)
        return Error{0, "Icon font must contain 1 byte to 8 MiB: " + fs::to_utf8(path)};
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return Error{0, "Cannot open icon font: " + fs::to_utf8(path)};
    std::string bytes(static_cast<std::size_t>(size), '\0');
    stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (stream.bad() || stream.gcount() != static_cast<std::streamsize>(bytes.size()) ||
        stream.peek() != std::char_traits<char>::eof())
        return Error{0, "Icon font changed or could not be read: " + fs::to_utf8(path)};
    return bytes;
}
bool overridden_path(const json::Value& overrides, std::string_view id) {
    const auto* root = overrides.as_object();
    const auto* fonts = root ? root->find("fonts") : nullptr;
    const auto* definition = fonts && fonts->as_object() ? fonts->as_object()->find(id) : nullptr;
    return definition && definition->as_object() && definition->as_object()->find("path");
}
}  // namespace
Status prepare_icon_fonts(ui::IconTheme& theme, const std::filesystem::path& theme_directory,
                          const std::filesystem::path& user_directory, const json::Value& overrides,
                          float size_px, const std::function<bool()>& cancelled,
                          const std::filesystem::path& resource_root) {
    if (!std::isfinite(size_px) || size_px <= 0 || size_px > 2048)
        return Error{0, "Invalid icon raster size"};
    size_px = std::max(1.0F, std::round(size_px));
    std::size_t font_bytes = 0;
    std::size_t mask_bytes = 0;
    std::size_t glyph_count = 0;
    const int maximum_dimension = std::clamp(static_cast<int>(std::ceil(size_px * 4)), 64, 1024);
    for (const auto& [id, spec] : theme.fonts) {
        if (cancelled()) return Error{0, "Icon font loading cancelled"};
        const auto relative = fs::from_utf8(spec.path);
        const auto& directory = overridden_path(overrides, id) ? user_directory : theme_directory;
        if (!relative.is_absolute() && directory.empty()) return Error{0, "Relative icon font needs a theme directory"};
        auto path = relative.is_absolute() ? relative : directory / relative;
        if (!resource_root.empty() && !overridden_path(overrides, id)) {
            if (relative.is_absolute()) return Error{0, "Plugin icon fonts must use relative resource paths"};
            const auto portable = path.lexically_relative(resource_root).generic_u8string();
            const auto checked = plugins::resource_path(resource_root, std::string(portable.begin(), portable.end()));
            if (!checked) return checked.error();
            path = *checked;
        }
        auto bytes = read_font(path);
        if (!bytes) return bytes.error();
        font_bytes += bytes->size();
        if (font_bytes > kMaxTotalFontBytes) return Error{0, "Icon font files exceed the combined 32 MiB limit"};
        if (cancelled()) return Error{0, "Icon font loading cancelled"};
        auto font = render::Font::from_bytes(std::move(*bytes), spec.face_index, size_px);
        if (!font) return Error{0, std::format("Icon font {}: {}", id, font.error().message)};
        std::map<char32_t, std::shared_ptr<const ui::IconGlyphRaster>> cache;
        for (auto& [unused, icon] : theme.icons) {
            if (icon.font != id) continue;
            if (cancelled()) return Error{0, "Icon font loading cancelled"};
            if (const auto found = cache.find(icon.glyph); found != cache.end()) {
                icon.raster = found->second;
                continue;
            }
            if (++glyph_count > 512) return Error{0, "Icon theme exceeds 512 unique custom glyphs"};
            std::vector<render::ShapedGlyph> shaped;
            if (font->has_glyph(icon.glyph)) {
                std::string text;
                utf8::append(text, icon.glyph);
                font->shape(text, shaped);
            }
            render::GlyphBitmap bitmap;
            if (shaped.size() == 1 && shaped[0].glyph != 0)
                bitmap = font->rasterize(shaped[0].glyph, 0, maximum_dimension);
            if (bitmap.width <= 0 || bitmap.height <= 0) {
                theme.warnings.push_back(std::format("No drawable glyph U+{:04X} in icon font {}; using fallback",
                    static_cast<std::uint32_t>(icon.glyph), id));
                cache.emplace(icon.glyph, nullptr);
                icon.raster.reset();
                continue;
            }
            mask_bytes += bitmap.pixels.size();
            if (mask_bytes > kMaxMasks) return Error{0, "Icon masks exceed the combined 16 MiB limit"};
            auto raster = std::make_shared<ui::IconGlyphRaster>();
            raster->resource = font->id();
            raster->glyph = static_cast<std::uint32_t>(icon.glyph);
            raster->size_px = size_px;
            raster->bitmap = std::move(bitmap);
            icon.raster = std::move(raster);
            cache.emplace(icon.glyph, icon.raster);
        }
    }
    return {};
}
}  // namespace b3ed::app
