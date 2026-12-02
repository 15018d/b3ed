// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/color_theme.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>

#include "core/json.hpp"
#include "core/utf8.hpp"

namespace b3ed::embedded {
extern const std::string_view dark_color_theme;
extern const std::string_view light_color_theme;
extern const std::string_view dracula_color_theme;
extern const std::string_view one_dark_color_theme;
extern const std::string_view nord_color_theme;
extern const std::string_view catppuccin_mocha_color_theme;
extern const std::string_view catppuccin_latte_color_theme;
}
namespace b3ed::ui {
namespace {
struct BuiltinTheme { std::string_view id; const std::string_view* text; };
constexpr std::array kBuiltinThemes{
    BuiltinTheme{"dark", &embedded::dark_color_theme},
    BuiltinTheme{"light", &embedded::light_color_theme},
    BuiltinTheme{"dracula", &embedded::dracula_color_theme},
    BuiltinTheme{"one-dark", &embedded::one_dark_color_theme},
    BuiltinTheme{"nord", &embedded::nord_color_theme},
    BuiltinTheme{"catppuccin-mocha", &embedded::catppuccin_mocha_color_theme},
    BuiltinTheme{"catppuccin-latte", &embedded::catppuccin_latte_color_theme},
};

struct Member { std::string_view name; render::Color EditorTheme::*value; };
constexpr Member kMembers[] = {
    {"icon_file", &EditorTheme::icon_file},
    {"icon_folder", &EditorTheme::icon_folder},
    {"icon_source", &EditorTheme::icon_source},
    {"icon_config", &EditorTheme::icon_config},
    {"icon_document", &EditorTheme::icon_document},
    {"icon_image", &EditorTheme::icon_image},
    {"icon_archive", &EditorTheme::icon_archive},
    {"icon_binary", &EditorTheme::icon_binary},

    {"background", &EditorTheme::background},
    {"gutter_background", &EditorTheme::gutter_background},
    {"line_number", &EditorTheme::line_number},
    {"line_number_current", &EditorTheme::line_number_current},
    {"text", &EditorTheme::text},
    {"whitespace", &EditorTheme::whitespace},
    {"current_line", &EditorTheme::current_line},
    {"selection", &EditorTheme::selection},
    {"find_match", &EditorTheme::find_match},
    {"caret", &EditorTheme::caret},
    {"preedit_background", &EditorTheme::preedit_background},
    {"preedit_underline", &EditorTheme::preedit_underline},
    {"status_background", &EditorTheme::status_background},
    {"status_text", &EditorTheme::status_text},
    {"status_error", &EditorTheme::status_error},
    {"panel_background", &EditorTheme::panel_background},
    {"panel_border", &EditorTheme::panel_border},
    {"panel_input_background", &EditorTheme::panel_input_background},
    {"list_selected", &EditorTheme::list_selected},
    {"list_match", &EditorTheme::list_match},
    {"dim_text", &EditorTheme::dim_text},
    {"tab_bar_background", &EditorTheme::tab_bar_background},
    {"tab_active_background", &EditorTheme::tab_active_background},
    {"tab_hover_background", &EditorTheme::tab_hover_background},
    {"tab_text", &EditorTheme::tab_text},
    {"tab_active_text", &EditorTheme::tab_active_text},
    {"tab_accent", &EditorTheme::tab_accent},
    {"tab_separator", &EditorTheme::tab_separator},
    {"diag_error", &EditorTheme::diag_error},
    {"diag_warning", &EditorTheme::diag_warning},
    {"diag_info", &EditorTheme::diag_info},
    {"diag_hint", &EditorTheme::diag_hint},
    {"diff_added", &EditorTheme::diff_added},
    {"diff_modified", &EditorTheme::diff_modified},
    {"diff_deleted", &EditorTheme::diff_deleted},
    {"git_modified", &EditorTheme::git_modified},
    {"git_added", &EditorTheme::git_added},
    {"git_ignored", &EditorTheme::git_ignored},
    {"git_conflict", &EditorTheme::git_conflict},
    {"sidebar_background", &EditorTheme::sidebar_background},
    {"sidebar_text", &EditorTheme::sidebar_text},
    {"sidebar_selected_inactive", &EditorTheme::sidebar_selected_inactive},
};
Result<render::Color> color(const json::Value& value, std::string_view key) {
    const auto* text = value.as_string();
    if (!text || (text->size() != 7 && text->size() != 9) || text->front() != '#')
        return Error{0, std::format("{}: expected #RRGGBB or #RRGGBBAA", key)};
    std::uint32_t number = 0;
    const auto parsed = std::from_chars(text->data() + 1, text->data() + text->size(), number, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != text->data() + text->size())
        return Error{0, std::format("{}: invalid hexadecimal color", key)};
    if (text->size() == 7) return render::Color::rgb(number);
    return render::Color::rgb(number >> 8U, static_cast<float>(number & 255U) / 255.0F);
}
Result<std::uint32_t> opaque_color(const json::Value& value, std::string_view key) {
    const auto parsed = color(value, key);
    if (!parsed) return parsed.error();
    if (parsed->a != 1) return Error{0, std::format("{}: terminal colors must be opaque", key)};
    return (static_cast<std::uint32_t>(std::lround(parsed->r * 255.0F)) << 16U) |
           (static_cast<std::uint32_t>(std::lround(parsed->g * 255.0F)) << 8U) |
           static_cast<std::uint32_t>(std::lround(parsed->b * 255.0F));
}
Status apply(ColorTheme& theme, const json::Object& root) {
    for (const auto& [section, value] : root) {
        if (section == "base") {
            if (!value.as_string() || !is_builtin_color_theme(*value.as_string()))
                return Error{0, "base: expected an installed built-in theme ID"};
        } else if (section == "name") {
            const auto* name = value.as_string();
            if (!name || name->empty() || name->size() > 128 ||
                std::ranges::any_of(*name, [](unsigned char c) { return c < 32 || c == 127; }))
                return Error{0, "name: expected a non-empty single-line string (up to 128 bytes)"};
            theme.name = *name;
        } else if (section == "colors" || section == "syntax") {
            const auto* entries = value.as_object();
            if (!entries) return Error{0, section + ": expected an object"};
            for (const auto& [key, entry] : *entries) {
                const auto parsed = color(entry, std::format("{}.{}", section, key));
                if (!parsed) return parsed.error();
                if (section == "colors") {
                    const auto* member = std::ranges::find(kMembers, key, &Member::name);
                    if (member == std::end(kMembers)) return Error{0, "Unknown theme color: " + key};
                    theme.colors.*member->value = *parsed;
                } else {
                    const auto* style = std::ranges::find(kStyleNames, key);
                    if (style == kStyleNames.end()) return Error{0, "Unknown syntax style: " + key};
                    theme.colors.syntax[static_cast<std::size_t>(style - kStyleNames.begin())] = *parsed;
                }
            }
        } else if (section == "terminal") {
            const auto* entries = value.as_object();
            if (!entries) return Error{0, "terminal: expected an object"};
            for (const auto& [key, entry] : *entries) {
                if (key == "palette") {
                    const auto* palette = entry.as_array();
                    if (!palette || palette->size() != 16)
                        return Error{0, "terminal.palette: expected exactly 16 colors"};
                    for (std::size_t i = 0; i < 16; ++i) {
                        const auto parsed = opaque_color((*palette)[i], "terminal.palette");
                        if (!parsed) return parsed.error();
                        theme.colors.terminal.ansi[i] = *parsed;
                    }
                } else if (key == "foreground" || key == "background") {
                    const auto parsed = opaque_color(entry, "terminal." + key);
                    if (!parsed) return parsed.error();
                    if (key == "foreground") theme.colors.terminal.foreground = *parsed;
                    else theme.colors.terminal.background = *parsed;
                } else {
                    return Error{0, "Unknown terminal color: " + key};
                }
            }
        } else {
            return Error{0, "Unknown theme section: " + section};
        }
    }
    // Стили, совпадающие с обычным текстом, наследуют его цвет, пока не заданы явно.
    const auto* syntax = root.find("syntax");
    for (const auto style : {Style::kDefault, Style::kVariable, Style::kParameter, Style::kOperator, Style::kEmbedded}) {
        const auto index = static_cast<std::size_t>(style);
        if (!syntax || !syntax->as_object() || !syntax->as_object()->find(kStyleNames[index]))
            theme.colors.syntax[index] = theme.colors.text;
    }
    return {};
}
ColorTheme embedded_theme(std::string_view id) {
    const auto doc = json::parse(builtin_color_theme_text(id));
    B3ED_VERIFY(doc && doc->as_object());
    ColorTheme theme;
    const auto status = apply(theme, *doc->as_object());
    B3ED_VERIFY(status);
    return theme;
}
}  // namespace
std::span<const std::string_view> builtin_color_theme_ids() {
    static constexpr auto ids = [] {
        std::array<std::string_view, kBuiltinThemes.size()> result{};
        for (std::size_t i = 0; i < result.size(); ++i) result[i] = kBuiltinThemes[i].id;
        return result;
    }();
    return ids;
}

bool is_builtin_color_theme(std::string_view id) {
    return std::ranges::find(kBuiltinThemes, id, &BuiltinTheme::id) != kBuiltinThemes.end();
}

std::string_view builtin_color_theme_text(std::string_view id) {
    const auto* entry = std::ranges::find(kBuiltinThemes, id, &BuiltinTheme::id);
    return *(entry == kBuiltinThemes.end() ? kBuiltinThemes.front().text : entry->text);
}

const ColorTheme& builtin_color_theme(std::string_view id) {
    static const auto themes = [] {
        std::array<ColorTheme, kBuiltinThemes.size()> result;
        for (std::size_t i = 0; i < result.size(); ++i) result[i] = embedded_theme(kBuiltinThemes[i].id);
        return result;
    }();
    const auto* entry = std::ranges::find(kBuiltinThemes, id, &BuiltinTheme::id);
    return themes[entry == kBuiltinThemes.end() ? 0 : static_cast<std::size_t>(entry - kBuiltinThemes.begin())];
}
Result<ColorTheme> parse_color_theme(std::string_view text) {
    if (text.size() > std::size_t{256} * 1024 || !utf8::is_valid(text))
        return Error{0, "Color theme must be UTF-8 and no larger than 256 KiB"};
    const auto doc = json::parse(text);
    if (!doc) return doc.error();
    const auto* root = doc->as_object();
    if (!root) return Error{0, "Color theme must be an object"};
    const auto* base = root->find("base");
    ColorTheme theme = builtin_color_theme(base && base->as_string() ? *base->as_string() : "dark");
    const auto status = apply(theme, *root);
    if (!status) return status.error();
    return theme;
}
}  // namespace b3ed::ui
