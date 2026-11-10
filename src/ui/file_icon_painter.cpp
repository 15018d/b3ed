// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/file_icon_painter.hpp"

#include <cmath>

#include "core/log.hpp"
#include "ui/widget.hpp"

namespace b3ed::embedded {
std::string_view icon_font() noexcept;
extern const std::string_view icon_font_license;
}
namespace b3ed::ui {
std::string_view builtin_icon_font_data() { return embedded::icon_font(); }
std::string_view builtin_icon_font_license() { return embedded::icon_font_license; }
bool FileIconPainter::prepare(float size) {
    if (std::abs(size - prepared_size_) < 0.01F) return font_.has_value();
    prepared_size_ = size;
    font_.reset();
    auto font = render::Font::from_bytes(std::string(builtin_icon_font_data()), 0, size);
    if (!font) {
        B3ED_WARN("File icon font: {}", font.error().message);
        return false;
    }
    font_ = std::move(*font);
    for (std::size_t i = 0; i < glyphs_.size(); ++i)
        font_->shape(builtin_icon_glyph(static_cast<BuiltinIcon>(i)), glyphs_[i]);
    return true;
}
void FileIconPainter::paint(PaintContext& context, const FileIcon& icon, const render::Rect& area) {
    if (!prepare(std::round(context.measurer.font().size())) || !font_) return;
    auto index = static_cast<std::size_t>(icon.symbol);
    if (index >= glyphs_.size() || glyphs_[index].empty() || glyphs_[index][0].glyph == 0) index = 0;
    const auto& glyphs = glyphs_[index];
    float width = 0;
    for (const auto& glyph : glyphs) width += glyph.x_advance;
    const auto& metrics = font_->metrics();
    const float x = area.x + std::round((area.w - width) / 2);
    const float baseline = area.y + std::round(((area.h - metrics.ascent - metrics.descent) / 2) + metrics.ascent);
    context.glyphs.draw(*font_, glyphs, x, baseline, file_icon_color(icon, context.theme));
}
}  // namespace b3ed::ui
