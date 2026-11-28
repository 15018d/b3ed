// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "render/text/font_set.hpp"

#include <format>
#include <limits>

#include "core/log.hpp"
#include "platform/fs.hpp"
#include "render/text/font_locator.hpp"

namespace b3ed::render {

Result<FontSet> FontSet::load(const std::string& query, float size_px) {
    std::error_code ec;
    std::optional<FontFile> file;
    if (std::filesystem::is_regular_file(fs::from_utf8(query), ec)) {
        file = FontFile{fs::from_utf8(query), 0};
    } else {
        file = find_font(query);
    }
    if (!file) return Error{0, std::format("font '{}' not found", query)};
    auto font = Font::load(file->path, file->face_index, size_px);
    if (!font) return font.error();

    FontSet set;
    // Для поиска запасных шрифтов нужен стиль, а не путь: путь → «monospace».
    set.query_ = std::filesystem::is_regular_file(fs::from_utf8(query), ec) ? "monospace" : query;
    set.size_px_ = size_px;
    set.by_path_.emplace(fs::to_utf8(file->path) + "#" + std::to_string(file->face_index), 0);
    set.fonts_.push_back(std::make_unique<Font>(std::move(*font)));
    B3ED_INFO("font: {} ({:.1f}px)", fs::to_utf8(file->path), size_px);
    return set;
}

FontSet::Index FontSet::font_for(char32_t cp) {
    if (primary().has_glyph(cp)) return 0;
    if (const auto it = by_cp_.find(cp); it != by_cp_.end()) return it->second;
    // Уже загруженные запасные шрифты проверяем до обращения к системе.
    for (std::size_t i = 1; i < fonts_.size(); ++i) {
        if (fonts_[i]->has_glyph(cp)) {
            const auto idx = static_cast<Index>(i);
            by_cp_.emplace(cp, idx);
            return idx;
        }
    }
    const Index idx = load_fallback(cp);
    by_cp_.emplace(cp, idx);
    return idx;
}

FontSet::Index FontSet::load_fallback(char32_t cp) {
    const auto file = find_fallback_font(query_, cp);
    if (!file) return 0;
    const std::string key = fs::to_utf8(file->path) + "#" + std::to_string(file->face_index);
    if (const auto it = by_path_.find(key); it != by_path_.end()) return it->second;
    if (fonts_.size() >= std::numeric_limits<Index>::max()) return 0;
    auto font = Font::load(file->path, file->face_index, size_px_);
    if (!font) {
        B3ED_WARN("fallback font {}: {}", fs::to_utf8(file->path), font.error().message);
        return 0;
    }
    const auto idx = static_cast<Index>(fonts_.size());
    fonts_.push_back(std::make_unique<Font>(std::move(*font)));
    by_path_.emplace(key, idx);
    B3ED_DEBUG("fallback font for U+{:04X}: {}", static_cast<std::uint32_t>(cp), fs::to_utf8(file->path));
    return idx;
}

Status FontSet::add_fallback(const std::filesystem::path& path, int face_index) {
    auto font = Font::load(path, face_index, size_px_);
    if (!font) return font.error();
    by_path_.emplace(fs::to_utf8(path) + "#" + std::to_string(face_index), static_cast<Index>(fonts_.size()));
    fonts_.push_back(std::make_unique<Font>(std::move(*font)));
    by_cp_.clear();  // новый шрифт может закрыть ранее «ненайденные» символы
    return {};
}

}  // namespace b3ed::render
