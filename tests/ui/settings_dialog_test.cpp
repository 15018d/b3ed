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

TEST_CASE("settings choices: every enum is visible and round-trips with its JSON type") {
    for (const auto& spec : config::builtin_schema().all()) {
        if (spec.choices.empty()) continue;
        CAPTURE(spec.key);
        const auto choices = setting_choices(spec);
        REQUIRE(choices.size() == spec.choices.size());
        for (std::size_t i = 0; i < choices.size(); ++i) {
            const auto parsed = json::parse(choices[i].id);
            REQUIRE(parsed);
            CHECK(*parsed == spec.choices[i]);
            CHECK_FALSE(choices[i].label.empty());
            CHECK(config::SettingsSchema::validate(spec, *parsed).empty());
        }
    }
}

TEST_CASE(
    "settings choices: tab widths include both bounds; continuous and large ranges stay editable") {
    const auto& schema = config::builtin_schema();
    const auto choices = setting_choices(*schema.find("tab_size"));
    REQUIRE(choices.size() == 16);
    CHECK(choices.front().id == "1");
    CHECK(choices.back().id == "16");
    for (const auto& choice : choices) {
        const auto value = json::parse(choice.id);
        REQUIRE(value);
        CHECK(value->is_integer());
        CHECK(config::SettingsSchema::validate(*schema.find("tab_size"), *value).empty());
    }
    for (const auto* key : {"font_size", "scroll_margin", "word_wrap", "font_face"})
        CHECK(setting_choices(*schema.find(key)).empty());
    const std::string path = R"(C:\Fonts\My "Custom" Font.ttf)";
    const auto custom = setting_choice(path, path);
    const auto decoded = json::parse(custom.id);
    REQUIRE(decoded);
    REQUIRE(decoded->as_string());
    CHECK(*decoded->as_string() == path);
    CHECK_FALSE(setting_choice("Custom...").id.empty());
}
