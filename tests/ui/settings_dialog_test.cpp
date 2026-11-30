// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/settings_dialog.hpp"

#include <doctest/doctest.h>

#include <algorithm>

using namespace b3ed;
using namespace b3ed::ui;

TEST_CASE("settings dialog: typed values use schema bounds and preserve literal strings") {
    const auto& schema = config::builtin_schema();
    const auto* width = schema.find("tab_size");
    REQUIRE(width);
    const auto valid = parse_setting_input(*width, "2");
    REQUIRE(valid);
    CHECK(valid->as_integer() == 2);
    for (const auto* text : {"0", "17", "2.5", "two", "true", "null", "\"2\""})
        CHECK_FALSE(parse_setting_input(*width, text));
    const auto* size = schema.find("font_size");
    REQUIRE(size);
    const auto fractional = parse_setting_input(*size, "15.5");
    REQUIRE(fractional);
    CHECK(fractional->as_number() == 15.5);
    CHECK_FALSE(parse_setting_input(*size, "201"));
    const auto* face = schema.find("font_face");
    REQUIRE(face);
    const auto path = parse_setting_input(*face, R"(C:\Fonts\My Font.ttf)");
    REQUIRE(path);
    REQUIRE(path->as_string());
    CHECK(*path->as_string() == R"(C:\Fonts\My Font.ttf)");
    CHECK_FALSE(parse_setting_input(*face, "font\nother"));
    const auto* whitespace = schema.find("draw_white_space");
    REQUIRE(whitespace);
    CHECK(parse_setting_input(*whitespace, "selection"));
    CHECK_FALSE(parse_setting_input(*whitespace, "unknown"));
}

TEST_CASE(
    "settings dialog: presented settings belong to an existing category and have editable types") {
    for (const auto& spec : config::builtin_schema().all()) {
        if (spec.title.empty()) continue;
        CAPTURE(spec.key);
        const auto categories = settings_categories();
        CHECK(std::ranges::find(categories, spec.category, &SettingsCategory::id) !=
              categories.end());
        CHECK_FALSE(spec.default_value.as_object());
        CHECK_FALSE(spec.default_value.as_array());
    }
}
