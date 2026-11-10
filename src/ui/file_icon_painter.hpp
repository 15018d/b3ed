// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Встроенный шрифт иконок в общем атласе. Загружается из памяти только при
// первом показе значков; при смене размера пересоздаётся без файлового I/O.
#include <array>
#include <optional>
#include <vector>

#include "render/text/font.hpp"
#include "ui/file_icons.hpp"

namespace b3ed::ui {
struct PaintContext;
std::string_view builtin_icon_font_data();
std::string_view builtin_icon_font_license();
class FileIconPainter {
public:
    void paint(PaintContext& context, const FileIcon& icon, const render::Rect& area);
private:
    bool prepare(float size);
    float prepared_size_ = 0;
    std::optional<render::Font> font_;
    std::array<std::vector<render::ShapedGlyph>, kBuiltinIconCount> glyphs_;
};
}  // namespace b3ed::ui
