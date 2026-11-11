// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/file_icons.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <set>

#include "core/json.hpp"
#include "core/utf8.hpp"

namespace b3ed::embedded {
extern const std::string_view file_icon_theme;
}
namespace b3ed::ui {
namespace {
constexpr std::array<char32_t, kBuiltinIconCount> kGlyphs{
    0xF15B, 0xF07B, 0xF07C, 0xF1C9, 0xF013, 0xF15C, 0xF1C5, 0xF1C6, 0xF2DB,
};
constexpr std::array<IconColorRole, kBuiltinIconCount> kRoles{
    IconColorRole::File, IconColorRole::Folder, IconColorRole::Folder, IconColorRole::Source,
    IconColorRole::Config, IconColorRole::Document, IconColorRole::Image, IconColorRole::Archive,
    IconColorRole::Binary,
};
constexpr std::array<std::string_view, 8> kColorNames{
    "icon_file", "icon_folder", "icon_source", "icon_config", "icon_document", "icon_image", "icon_archive", "icon_binary",
};
std::string lower_ascii(std::string_view text) {
    std::string result(text);
    for (char& c : result) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return result;
}
bool valid_name(std::string_view name, std::size_t limit) {
    return !name.empty() && name.size() <= limit && name.find_first_of("/\\") == std::string_view::npos &&
        std::ranges::none_of(name, [](unsigned char c) { return c < 32 || c == 127; });
}
Result<char32_t> codepoint(std::string_view text) {
    char32_t value = 0;
    if (text.starts_with("U+") || text.starts_with("u+")) {
        if (text.size() < 3 || text.size() > 8) return Error{0, "glyph: expected U+hex or one Unicode scalar"};
        std::uint32_t parsed_value = 0;
        const auto parsed = std::from_chars(text.data() + 2, text.data() + text.size(), parsed_value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
            return Error{0, "glyph: invalid hexadecimal codepoint"};
        value = static_cast<char32_t>(parsed_value);
    } else {
        if (text.empty()) return Error{0, "glyph must not be empty"};
        const auto decoded = utf8::decode(text, 0);
        if (decoded.len != text.size()) return Error{0, "glyph must contain one Unicode scalar"};
        value = decoded.cp;
    }
    if (value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF) || value < 0x21 ||
        (value >= 0x7F && value <= 0x9F)) return Error{0, "glyph must be a printable Unicode scalar"};
    return value;
}
Status font_definitions(IconTheme& theme, const json::Value& value) {
    const auto* fonts = value.as_object();
    if (!fonts || fonts->size() > 8) return Error{0, "fonts must be an object with up to 8 font definitions"};
    for (const auto& [id, entry] : *fonts) {
        if (!valid_name(id, 128)) return Error{0, "Invalid font id: " + id};
        const auto* object = entry.as_object();
        if (!object) return Error{0, "Font definition must be an object: " + id};
        IconFontSpec spec;
        if (const auto old = theme.fonts.find(id); old != theme.fonts.end()) spec = old->second;
        for (const auto& [key, item] : *object) {
            if (key == "path") {
                const auto* path = item.as_string();
                if (!path || path->empty() || path->size() > 4096 ||
                    std::ranges::any_of(*path, [](unsigned char c) { return c < 32 || c == 127; }))
                    return Error{0, "Font path must be a non-empty UTF-8 file path: " + id};
                spec.path = *path;
            } else if (key == "face_index") {
                const auto index = item.as_integer();
                if (!index || *index < 0 || *index > 255) return Error{0, "face_index must be an integer from 0 to 255"};
                spec.face_index = static_cast<int>(*index);
            } else {
                return Error{0, "Unknown font definition key: " + key};
            }
        }
        if (spec.path.empty()) return Error{0, "Font needs a path: " + id};
        theme.fonts[id] = std::move(spec);
    }
    if (theme.fonts.size() > 8) return Error{0, "The combined icon theme may use at most 8 fonts"};
    return {};
}
Status definition(IconTheme& theme, const std::string& id, const json::Value& value) {
    if (!valid_name(id, 128)) return Error{0, "Invalid icon id: " + id};
    const auto* object = value.as_object();
    if (!object) return Error{0, "Icon definition must be an object: " + id};
    for (const auto& [key, unused] : *object)
        if (key != "builtin" && key != "color" && key != "font" && key != "glyph" && key != "fallback")
            return Error{0, "Unknown icon definition key: " + key};
    FileIcon icon;
    const auto old = theme.icons.find(id);
    if (old != theme.icons.end()) icon = old->second;
    else if (!object->find("builtin") && !object->find("font"))
        return Error{0, "New icon needs a builtin symbol or font and glyph: " + id};
    const auto set_symbol = [&](const json::Value& field, bool reset) -> Status {
        if (!field.as_string()) return Error{0, "Expected a builtin symbol name: " + id};
        const auto* symbol = std::ranges::find(kBuiltinIconNames, *field.as_string());
        if (symbol == kBuiltinIconNames.end()) return Error{0, "Unknown builtin icon: " + *field.as_string()};
        const auto index = static_cast<std::size_t>(symbol - kBuiltinIconNames.begin());
        if (reset) {
            icon = {static_cast<BuiltinIcon>(index), kRoles[index], std::nullopt};
        } else {
            icon.symbol = static_cast<BuiltinIcon>(index);
            icon.role = kRoles[index];
        }
        return {};
    };
    if (const auto* builtin = object->find("builtin")) {
        if (object->find("font") || object->find("glyph") || object->find("fallback"))
            return Error{0, "builtin cannot be combined with font, glyph or fallback: " + id};
        const auto status = set_symbol(*builtin, true);
        if (!status) return status;
    }
    if (const auto* font = object->find("font")) {
        if (!font->as_string() || !valid_name(*font->as_string(), 128)) return Error{0, "Invalid font reference: " + id};
        icon.font = *font->as_string();
    }
    if (const auto* glyph = object->find("glyph")) {
        if (!glyph->as_string()) return Error{0, "glyph must be a Unicode string: " + id};
        const auto parsed = codepoint(*glyph->as_string());
        if (!parsed) return parsed.error();
        icon.glyph = *parsed;
    }
    if (const auto* fallback = object->find("fallback")) {
        if (icon.font.empty()) return Error{0, "fallback requires a custom font glyph: " + id};
        const auto status = set_symbol(*fallback, false);
        if (!status) return status;
    }
    if ((!icon.font.empty() && icon.glyph == 0) || (icon.font.empty() && icon.glyph != 0))
        return Error{0, "Custom icon needs both font and glyph: " + id};
    if (const auto* color = object->find("color")) {
        const auto* name = color->as_string();
        if (!name) return Error{0, "Icon color must be a role or #RRGGBB: " + id};
        const auto* role = std::ranges::find(kColorNames, *name);
        if (role != kColorNames.end()) {
            icon.role = static_cast<IconColorRole>(role - kColorNames.begin());
            icon.rgb.reset();
        } else {
            if (name->size() != 7 || name->front() != '#')
                return Error{0, "Unknown icon color role or invalid #RRGGBB: " + *name};
            std::uint32_t rgb = 0;
            const auto parsed = std::from_chars(name->data() + 1, name->data() + name->size(), rgb, 16);
            if (parsed.ec != std::errc{} || parsed.ptr != name->data() + name->size())
                return Error{0, "Invalid icon color: " + *name};
            icon.rgb = rgb;
        }
    }
    theme.icons[id] = icon;
    return {};
}
Status rules(std::map<std::string, std::string, std::less<>>& target, const json::Value& value,
             bool extensions) {
    const auto* entries = value.as_object();
    if (!entries || entries->size() > 4096) return Error{0, "Icon rules must be an object with up to 4096 entries"};
    std::set<std::string> seen;
    for (const auto& [key, entry] : *entries) {
        if (!valid_name(key, 1024) || (extensions && (key.front() == '.' || key.back() == '.')))
            return Error{0, "Invalid icon rule: " + key};
        const auto normalized = extensions ? lower_ascii(key) : key;
        if (!seen.insert(normalized).second) return Error{0, "Duplicate icon rule: " + normalized};
        if (entry.is_null()) {
            target.erase(normalized);
        } else {
            const auto* id = entry.as_string();
            if (!id || !valid_name(*id, 128)) return Error{0, "Icon rule needs an icon id or null: " + key};
            target[normalized] = *id;
        }
    }
    return {};
}
Result<IconTheme> apply(IconTheme theme, const json::Object& root) {
    theme.warnings.clear();
    for (auto& [unused, icon] : theme.icons) icon.raster.reset();
    for (const auto& [key, value] : root)
        if (key != "base" && key != "name" && key != "icons" && key != "fonts" && key != "file_names" &&
            key != "extensions" && key != "folder_names" && key != "file" && key != "folder" && key != "folder_expanded")
            return Error{0, "Unknown icon theme section: " + key};
    if (const auto* base = root.find("base"); base && (!base->as_string() || *base->as_string() != "builtin"))
        return Error{0, "Icon theme base must be builtin"};
    if (const auto* name = root.find("name")) {
        if (!name->as_string() || !valid_name(*name->as_string(), 128))
            return Error{0, "Icon theme name must be a non-empty single-line string"};
        theme.name = *name->as_string();
    }
    if (const auto* fonts = root.find("fonts")) {
        const auto status = font_definitions(theme, *fonts);
        if (!status) return status.error();
    }
    if (const auto* icons = root.find("icons")) {
        const auto* entries = icons->as_object();
        if (!entries || entries->size() > 512) return Error{0, "icons must be an object with up to 512 definitions"};
        for (const auto& [id, entry] : *entries) {
            const auto status = definition(theme, id, entry);
            if (!status) return status.error();
        }
    }
    for (const auto& key : {"file_names", "extensions", "folder_names"}) {
        const auto* value = root.find(key);
        if (!value) continue;
        auto* target = &theme.file_names;
        if (key == std::string_view("extensions")) target = &theme.extensions;
        if (key == std::string_view("folder_names")) target = &theme.folder_names;
        const auto status = rules(*target, *value, key == std::string_view("extensions"));
        if (!status) return status.error();
    }
    for (const auto& key : {"file", "folder", "folder_expanded"}) {
        const auto* value = root.find(key);
        if (!value) continue;
        if (!value->as_string()) return Error{0, std::string(key) + " must be an icon id"};
        if (key == std::string_view("file")) theme.file = *value->as_string();
        else if (key == std::string_view("folder")) theme.folder = *value->as_string();
        else theme.folder_expanded = *value->as_string();
    }
    for (const auto& [id, icon] : theme.icons)
        if (!icon.font.empty() && !theme.fonts.contains(icon.font))
            return Error{0, "Unknown icon font: " + icon.font + " (" + id + ")"};
    for (const auto* map : {&theme.file_names, &theme.extensions, &theme.folder_names})
        for (const auto& [unused, id] : *map)
            if (!theme.icons.contains(id)) return Error{0, "Unknown icon reference: " + id};
    for (const auto& id : {theme.file, theme.folder, theme.folder_expanded})
        if (!theme.icons.contains(id)) return Error{0, "Unknown default icon reference: " + id};
    return theme;
}
}  // namespace
std::string_view builtin_icon_theme_text() { return embedded::file_icon_theme; }
const IconTheme& builtin_icon_theme() {
    static const IconTheme builtin = [] {
        const auto root = json::parse(builtin_icon_theme_text());
        B3ED_VERIFY(root && root->as_object());
        IconTheme initial;
        auto theme = apply(std::move(initial), *root->as_object());
        B3ED_VERIFY(theme);
        return std::move(*theme);
    }();
    return builtin;
}
Result<IconTheme> parse_icon_theme(std::string_view text) {
    if (text.size() > std::size_t{256} * 1024 || !utf8::is_valid(text))
        return Error{0, "Icon theme must be UTF-8 and no larger than 256 KiB"};
    const auto root = json::parse(text);
    if (!root) return root.error();
    if (!root->as_object()) return Error{0, "Icon theme must be an object"};
    return apply(builtin_icon_theme(), *root->as_object());
}
Result<IconTheme> override_icon_theme(const IconTheme& base, const json::Value& overrides) {
    const auto* root = overrides.as_object();
    if (!root) return Error{0, "icon_theme_overrides must be an object"};
    if (root->find("base") || root->find("name")) return Error{0, "icon_theme_overrides cannot change base or name"};
    const auto text = json::write(overrides, {.indent = 0});
    if (text.size() > std::size_t{256} * 1024 || !utf8::is_valid(text))
        return Error{0, "icon_theme_overrides must be UTF-8 and no larger than 256 KiB"};
    return apply(base, *root);
}
std::optional<FileIcon> IconTheme::icon_for(std::string_view filename, bool directory, bool expanded) const {
    if (!enabled) return std::nullopt;
    const std::string* id = directory ? &folder : &file;
    if (directory && expanded) id = &folder_expanded;
    const auto& names = directory ? folder_names : file_names;
    if (const auto found = names.find(filename); found != names.end()) {
        id = &found->second;
    } else if (!directory) {
        auto dot = filename.find('.', filename.starts_with('.') ? 1 : 0);
        while (dot != std::string_view::npos) {
            const auto extension = extensions.find(lower_ascii(filename.substr(dot + 1)));
            if (extension != extensions.end()) { id = &extension->second; break; }
            dot = filename.find('.', dot + 1);
        }
    }
    const auto found = icons.find(*id);
    return found == icons.end() ? FileIcon{} : found->second;
}
std::string builtin_icon_glyph(BuiltinIcon icon) {
    const auto index = static_cast<std::size_t>(icon);
    std::string text;
    utf8::append(text, index < kGlyphs.size() ? kGlyphs[index] : kGlyphs[0]);
    return text;
}
render::Color file_icon_color(const FileIcon& icon, const EditorTheme& theme) {
    if (icon.rgb) return render::Color::rgb(*icon.rgb);
    switch (icon.role) {
        case IconColorRole::File: return theme.icon_file;
        case IconColorRole::Folder: return theme.icon_folder;
        case IconColorRole::Source: return theme.icon_source;
        case IconColorRole::Config: return theme.icon_config;
        case IconColorRole::Document: return theme.icon_document;
        case IconColorRole::Image: return theme.icon_image;
        case IconColorRole::Archive: return theme.icon_archive;
        case IconColorRole::Binary: return theme.icon_binary;
    }
    return theme.icon_file;
}
}  // namespace b3ed::ui
