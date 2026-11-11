// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Тема иконок — проверенные данные и сопоставления имён, без файлового I/O.
// Результат выбора хранится в строке дерева; paint не ищет правила и ресурсы.
#include <array>
#include <map>
#include <cstdint>
#include <vector>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "core/result.hpp"
#include "core/json.hpp"
#include "ui/theme.hpp"

namespace b3ed::ui {
struct IconGlyphRaster;
enum class BuiltinIcon : std::uint8_t {
    File, Folder, FolderOpen, Source, Config, Document, Image, Archive, Binary, Count,
};
enum class IconColorRole : std::uint8_t {
    File, Folder, Source, Config, Document, Image, Archive, Binary,
};
inline constexpr std::size_t kBuiltinIconCount = static_cast<std::size_t>(BuiltinIcon::Count);
inline constexpr std::array<std::string_view, kBuiltinIconCount> kBuiltinIconNames{
    "file", "folder", "folder-open", "source", "config", "document", "image", "archive", "binary",
};
struct FileIcon {
    BuiltinIcon symbol = BuiltinIcon::File;
    IconColorRole role = IconColorRole::File;
    std::optional<std::uint32_t> rgb;
    std::string font = {};  // NOLINT(readability-redundant-member-init): aggregate init GCC
    char32_t glyph = 0;
    std::shared_ptr<const IconGlyphRaster> raster = {};  // NOLINT(readability-redundant-member-init)
    friend bool operator==(const FileIcon&, const FileIcon&) = default;
};
struct IconFontSpec {
    std::string path;
    int face_index = 0;
};
struct IconTheme {
    std::string name;
    bool enabled = true;
    std::map<std::string, FileIcon, std::less<>> icons;
    std::map<std::string, IconFontSpec, std::less<>> fonts;
    std::vector<std::string> warnings;
    std::map<std::string, std::string, std::less<>> file_names;
    std::map<std::string, std::string, std::less<>> extensions;
    std::map<std::string, std::string, std::less<>> folder_names;
    std::string file = "file";
    std::string folder = "folder";
    std::string folder_expanded = "folder-open";

    std::optional<FileIcon> icon_for(std::string_view filename, bool directory, bool expanded) const;
};
std::string_view builtin_icon_theme_text();
const IconTheme& builtin_icon_theme();
Result<IconTheme> parse_icon_theme(std::string_view text);
Result<IconTheme> override_icon_theme(const IconTheme& base, const json::Value& overrides);
std::string builtin_icon_glyph(BuiltinIcon icon);
render::Color file_icon_color(const FileIcon& icon, const EditorTheme& theme);
}  // namespace b3ed::ui
