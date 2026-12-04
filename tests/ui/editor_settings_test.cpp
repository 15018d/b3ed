// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Применение настроек вида: ручные переключатели, языковые слои и отступы.
#include <doctest/doctest.h>

#include "config/settings.hpp"
#include "core/document.hpp"
#include "ui/editor_controller.hpp"
#include "ui/editor_settings.hpp"

using namespace b3ed;
using namespace b3ed::ui;
using config::Layer;

TEST_CASE("editor settings: initial configuration and identical reloads") {
    config::Settings settings(config::builtin_schema());
    REQUIRE(settings.set_layer_text(Layer::kUser,
        R"({"word_wrap":true,"draw_white_space":"selection","detect_indentation":false,
             "tab_size":8,"translate_tabs_to_spaces":false,"auto_indent":false,
             "smart_backspace":false,"scroll_margin":8,"scroll_past_end":false})", "user"));
    const Document doc("abc");
    EditorSettings applied;
    EditorOptions options;
    REQUIRE(applied.apply(options, doc.text(), settings, "plain"));
    CHECK(options.word_wrap);
    CHECK(options.draw_white_space == WhitespaceMode::Selection);
    CHECK(options.indent == IndentStyle{true, 8});
    CHECK_FALSE(options.auto_indent);
    CHECK_FALSE(options.smart_backspace);
    CHECK(options.scroll_margin_lines == 8);
    CHECK_FALSE(options.scroll_beyond_last_line);
#if B3ED_WITH_TOOLS
    REQUIRE(settings.set(Layer::kUser, "auto_match_enabled", true));
    REQUIRE(settings.set(Layer::kUser, "indent_brackets", true));
    CHECK(applied.apply(options, doc.text(), settings, "plain"));
    CHECK(options.auto_match_enabled);
    CHECK(options.indent_brackets);
    CHECK_FALSE(options.smart_indent);
#endif
    CHECK_FALSE(applied.apply(options, doc.text(), settings, "plain"));
}

TEST_CASE("editor settings: unrelated changes preserve view overrides and language metadata") {
    config::Settings settings(config::builtin_schema());
    const Document doc("text");
    EditorSettings applied;
    EditorOptions options;
    (void)applied.apply(options, doc.text(), settings, "plain");
    options.word_wrap = true;
    options.draw_white_space = WhitespaceMode::All;
#if B3ED_WITH_TOOLS
    options.indent_syntax = IndentSyntax::Cpp;
    options.line_comment = "//";
    options.block_comment = {"/*", "*/"};
#endif
    const auto expected = options;
    REQUIRE(settings.set(Layer::kUser, "auto_save", "after_delay"));
    CHECK_FALSE(applied.apply(options, doc.text(), settings, "plain"));
    CHECK(options == expected);
    REQUIRE(settings.set(Layer::kUser, "scroll_margin", 7));
    CHECK(applied.apply(options, doc.text(), settings, "plain"));
    CHECK(options.scroll_margin_lines == 7);
    CHECK(options.word_wrap);
    CHECK(options.draw_white_space == WhitespaceMode::All);
#if B3ED_WITH_TOOLS
    CHECK(options.line_comment == "//");
    CHECK(options.block_comment == BlockComment{"/*", "*/"});
    CHECK(options.indent_syntax == IndentSyntax::Cpp);
#endif
    CHECK_FALSE(EditorSettings::affected(std::vector<std::string>{"auto_save", "color_theme", "font_size"}));
    CHECK(EditorSettings::affected(std::vector<std::string>{"caret_blink", "word_wrap"}));
}

TEST_CASE("editor settings: language changes affect only views with different effective values") {
    config::Settings settings(config::builtin_schema());
    REQUIRE(settings.set_layer_text(Layer::kUser,
        R"({"[cpp]":{"word_wrap":false,"draw_white_space":"none"}})", "user"));
    const Document doc("text");
    EditorSettings cpp, python;
    EditorOptions c, p;
    (void)cpp.apply(c, doc.text(), settings, "cpp");
    (void)python.apply(p, doc.text(), settings, "python");
    c.word_wrap = true; c.draw_white_space = WhitespaceMode::All;
    REQUIRE(settings.set_layer_text(Layer::kProject,
        R"({"word_wrap":true,"[python]":{"draw_white_space":"selection"}})", "project"));
    CHECK_FALSE(cpp.apply(c, doc.text(), settings, "cpp"));
    CHECK(c.word_wrap);
    CHECK(c.draw_white_space == WhitespaceMode::All);
    CHECK(python.apply(p, doc.text(), settings, "python"));
    CHECK(p.word_wrap);
    CHECK(p.draw_white_space == WhitespaceMode::Selection);
    // Смена языка — явное применение его полного набора параметров.
    CHECK(cpp.apply(c, doc.text(), settings, "python"));
    CHECK(c.draw_white_space == WhitespaceMode::Selection);
}

TEST_CASE("editor settings: explicit changes apply even if an override already has that value") {
    config::Settings settings(config::builtin_schema());
    const Document doc("text");
    EditorSettings applied;
    EditorOptions options;
    (void)applied.apply(options, doc.text(), settings, "plain");
    options.word_wrap = true;
    REQUIRE(settings.set(Layer::kUser, "word_wrap", true));
    CHECK_FALSE(applied.apply(options, doc.text(), settings, "plain"));
    REQUIRE(settings.set(Layer::kUser, "word_wrap", false));
    CHECK(applied.apply(options, doc.text(), settings, "plain"));
    CHECK_FALSE(options.word_wrap);
}

TEST_CASE("editor settings: indentation is detected only when its configuration changes") {
    config::Settings settings(config::builtin_schema());
    Document doc("    first\n    second\n");
    EditorSettings applied;
    EditorOptions options;
    (void)applied.apply(options, doc.text(), settings, "plain");
    CHECK(options.indent == IndentStyle{false, 4});
    REQUIRE(doc.replace(0, doc.text().size(), "\tfirst\n\tsecond\n"));
    REQUIRE(settings.set(Layer::kUser, "word_wrap", true));
    CHECK(applied.apply(options, doc.text(), settings, "plain"));
    CHECK(options.indent == IndentStyle{false, 4});
    REQUIRE(settings.set_layer_text(Layer::kUser,
        R"({"word_wrap":true,"tab_size":2,"detect_indentation":false})", "user"));
    CHECK(applied.apply(options, doc.text(), settings, "plain"));
    CHECK(options.indent == IndentStyle{false, 2});
    CHECK(doc.text().text() == "\tfirst\n\tsecond\n");
}
