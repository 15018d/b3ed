// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include "ui/color_theme.hpp"
#include "ui/file_icon_painter.hpp"

using namespace b3ed;
using namespace b3ed::ui;

TEST_CASE("icons: built-in categories, folders and generic fallback") {
    const auto& theme = builtin_icon_theme();
    REQUIRE(theme.icons.size() == kBuiltinIconCount);
    CHECK(theme.icon_for("foo", false, false)->symbol == BuiltinIcon::File);
    CHECK(theme.icon_for("main.CPP", false, false)->symbol == BuiltinIcon::Source);
    CHECK(theme.icon_for("CMakeLists.txt", false, false)->symbol == BuiltinIcon::Config);
    CHECK(theme.icon_for("readme.md", false, false)->symbol == BuiltinIcon::Document);
    CHECK(theme.icon_for("picture.png", false, false)->symbol == BuiltinIcon::Image);
    CHECK(theme.icon_for("backup.tar.gz", false, false)->symbol == BuiltinIcon::Archive);
    CHECK(theme.icon_for("module.wasm", false, false)->symbol == BuiltinIcon::Binary);
    CHECK(theme.icon_for("src.cpp", true, false)->symbol == BuiltinIcon::Folder);
    CHECK(theme.icon_for("src.cpp", true, true)->symbol == BuiltinIcon::FolderOpen);
}
TEST_CASE("icons: exact names beat compound extensions, extension case folding and dotfiles") {
    const auto theme = parse_icon_theme(R"({"extensions":{"test.ts":"binary","TS":"source"},
        "file_names":{"a.test.ts":"image",".env":"config"}})");
    REQUIRE(theme);
    CHECK(theme->icon_for("a.test.ts", false, false)->symbol == BuiltinIcon::Image);
    CHECK(theme->icon_for("a.TEST.TS", false, false)->symbol == BuiltinIcon::Binary);
    CHECK(theme->icon_for("other.test.ts", false, false)->symbol == BuiltinIcon::Binary);
    CHECK(theme->icon_for("файл.Ts", false, false)->symbol == BuiltinIcon::Source);
    CHECK(theme->icon_for(".env", false, false)->symbol == BuiltinIcon::Config);
    CHECK(theme->icon_for(".ts", false, false)->symbol == BuiltinIcon::File);
    CHECK(theme->icon_for(".config.ts", false, false)->symbol == BuiltinIcon::Source);
}
TEST_CASE("icons: definitions can follow references and inherit or override colors") {
    const auto theme = parse_icon_theme(R"({"file_names":{"special":"custom"},
        "icons":{"custom":{"builtin":"source","color":"#123456"},
                 "source":{"color":"icon_config"}},"folder_names":{"src":"image"},"file":"document"})");
    REQUIRE(theme);
    const auto custom = theme->icon_for("special", false, false);
    REQUIRE(custom);
    CHECK(custom->symbol == BuiltinIcon::Source);
    CHECK(custom->rgb == 0x123456);
    CHECK(theme->icon_for("a.cpp", false, false)->role == IconColorRole::Config);
    CHECK(theme->icon_for("src", true, false)->symbol == BuiltinIcon::Image);
    CHECK(theme->icon_for("src", true, true)->symbol == BuiltinIcon::Image);
    CHECK(theme->icon_for("unknown", false, false)->symbol == BuiltinIcon::Document);
    CHECK(builtin_icon_theme().icon_for("a.cpp", false, false)->role == IconColorRole::Source);
}
TEST_CASE("icons: null removes inherited rules and disabled themes reserve no icons") {
    auto theme = parse_icon_theme(R"({"extensions":{"cpp":null},"file_names":{"README":null}})");
    REQUIRE(theme);
    CHECK(theme->icon_for("a.cpp", false, false)->symbol == BuiltinIcon::File);
    CHECK(theme->icon_for("README", false, false)->symbol == BuiltinIcon::File);
    theme->enabled = false;
    CHECK_FALSE(theme->icon_for("src", true, true));
    CHECK_FALSE(theme->icon_for("a.py", false, false));
}
TEST_CASE("icons: invalid schema and unresolved references reject the whole theme") {
    for (const auto text : {"{", "[]", R"({"base":"custom"})", R"({"name":""})",
         R"({"name":"bad\nname"})", R"({"unknown":{}})", R"({"icons":[]})",
         R"({"icons":{"new":{}}})", R"({"icons":{"file":{"builtin":"missing"}}})",
         R"({"icons":{"file":{"font":"x"}}})", R"({"icons":{"file":{"color":"red"}}})",
         R"({"icons":{"file":{"color":"#GG1234"}}})", R"({"icons":{"file":{"color":1}}})",
         R"({"icons":{"file":{"color":"#00112280"}}})", R"({"extensions":{".ts":"source"}})",
         R"({"extensions":{"ts":"source","TS":"image"}})", R"({"file_names":{"a/b":"file"}})",
         R"({"extensions":{"ts":1}})", R"({"file_names":{"x":"undefined"}})",
         R"({"folder_names":{"x":"undefined"}})", R"({"file":"undefined"})", R"({"folder":1})"})
        CHECK_FALSE(parse_icon_theme(text));
    CHECK_FALSE(parse_icon_theme(std::string(256 * 1024 + 1, ' ')));
    CHECK_FALSE(parse_icon_theme(std::string("{\"name\":\"\xFF\"}")));
}
TEST_CASE("icons: semantic colors follow color themes and literal colors stay fixed") {
    const auto icon = builtin_icon_theme().icon_for("a.cpp", false, false);
    REQUIRE(icon);
    const auto& dark = builtin_color_theme("dark").colors;
    const auto& light = builtin_color_theme("light").colors;
    CHECK(file_icon_color(*icon, dark).r == dark.icon_source.r);
    CHECK(file_icon_color(*icon, light).r == light.icon_source.r);
    CHECK(file_icon_color(*icon, light).r != file_icon_color(*icon, dark).r);
    FileIcon literal = *icon;
    literal.rgb = 0x123456;
    CHECK(file_icon_color(literal, light).r == file_icon_color(literal, dark).r);
    CHECK(file_icon_color(literal, light).g == doctest::Approx(52.0 / 255));
}
TEST_CASE("icons: definition and rule limits bound theme size") {
    std::string document = R"({"icons":{)";
    for (int i = 0; i < 513; ++i) {
        if (i) document += ',';
        document += "\"x" + std::to_string(i) + R"(":{"builtin":"file"})";
    }
    document += "}}";
    CHECK_FALSE(parse_icon_theme(document));
    document = R"({"extensions":{)";
    for (int i = 0; i < 4097; ++i) {
        if (i) document += ',';
        document += "\"x" + std::to_string(i) + R"(":"file")";
    }
    document += "}}";
    CHECK_FALSE(parse_icon_theme(document));
}
TEST_CASE("icons: embedded font covers every symbol at text sizes without system fonts") {
    CHECK(builtin_icon_font_data().size() == 426112);
    CHECK(builtin_icon_font_license().find("SIL OPEN FONT LICENSE") != std::string_view::npos);
    for (const float size : {12.0F, 16.0F, 24.0F, 32.0F}) {
        auto font = render::Font::from_bytes(std::string(builtin_icon_font_data()), 0, size);
        REQUIRE(font);
        for (std::size_t i = 0; i < kBuiltinIconCount; ++i) {
            std::vector<render::ShapedGlyph> glyphs;
            font->shape(builtin_icon_glyph(static_cast<BuiltinIcon>(i)), glyphs);
            REQUIRE(glyphs.size() == 1);
            REQUIRE(glyphs[0].glyph != 0);
            const auto bitmap = font->rasterize(glyphs[0].glyph, 0);
            CHECK(bitmap.width > 0);
            CHECK(bitmap.height > 0);
            CHECK(bitmap.width <= size * 1.5F);
            CHECK(bitmap.height <= size * 1.5F);
        }
    }
    CHECK_FALSE(render::Font::from_bytes({}, 0, 16));
    CHECK_FALSE(render::Font::from_bytes("not a font", 0, 16));
}
