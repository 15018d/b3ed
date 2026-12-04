// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "ui/editor_settings.hpp"

#include <algorithm>
#include <array>

#include "config/settings.hpp"
#include "ui/editor_controller.hpp"

namespace b3ed::ui {
namespace {
constexpr std::string_view kKeys[]{
    "tab_size", "translate_tabs_to_spaces", "detect_indentation", "auto_indent",
    "smart_backspace", "scroll_margin", "scroll_past_end", "word_wrap",
    "draw_white_space",
#if B3ED_WITH_TOOLS
    "auto_match_enabled", "indent_brackets", "smart_indent",
#endif
};
}

bool EditorSettings::affected(std::span<const std::string> keys) {
    return std::ranges::any_of(keys, [](const auto& key) { return std::ranges::find(kKeys, key) != std::end(kKeys); });
}

bool EditorSettings::apply(EditorOptions& options, const TextSnapshot& text,
                           const config::Settings& settings, std::string_view language) {
    const auto before = options;
    const auto changed = [&](std::string_view key) {
        const auto* previous = values_.find(key);
        return language_ != language || !previous || *previous != settings.get(key, language);
    };
    if (changed("tab_size") || changed("translate_tabs_to_spaces") || changed("detect_indentation")) {
        const IndentStyle configured{.use_tabs = !settings.get_bool("translate_tabs_to_spaces", language),
                                     .width = static_cast<int>(settings.get_int("tab_size", language)),};
        options.indent = settings.get_bool("detect_indentation", language)
                             ? detect_indentation(text, configured) : configured;
    }
    if (changed("auto_indent")) options.auto_indent = settings.get_bool("auto_indent", language);
    if (changed("smart_backspace")) options.smart_backspace = settings.get_bool("smart_backspace", language);
    if (changed("scroll_margin")) options.scroll_margin_lines = static_cast<float>(settings.get_int("scroll_margin", language));
    if (changed("scroll_past_end")) options.scroll_beyond_last_line = settings.get_bool("scroll_past_end", language);
    if (changed("word_wrap")) options.word_wrap = settings.get_bool("word_wrap", language);
    if (changed("draw_white_space")) {
        const auto value = settings.get_string("draw_white_space", language);
        options.draw_white_space = WhitespaceMode::None;
        if (value == "selection") options.draw_white_space = WhitespaceMode::Selection;
        if (value == "all") options.draw_white_space = WhitespaceMode::All;
    }
#if B3ED_WITH_TOOLS
    if (changed("auto_match_enabled")) options.auto_match_enabled = settings.get_bool("auto_match_enabled", language);
    if (changed("indent_brackets")) options.indent_brackets = settings.get_bool("indent_brackets", language);
    if (changed("smart_indent")) options.smart_indent = settings.get_bool("smart_indent", language);
#endif
    for (const auto key : kKeys) values_.set(std::string(key), settings.get(key, language));
    language_ = language;
    return options != before;
}
}  // namespace b3ed::ui
