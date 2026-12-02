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

TEST_CASE("settings search: words match titles, keys and descriptions across categories") {
    const config::Settings settings(config::builtin_schema());
    const auto has = [](const auto& values, std::string_view key) {
        return std::ranges::any_of(values, [&](const auto* spec) { return spec->key == key; });
    };
    CHECK(has(filter_settings(settings, "all", "TAB WIDTH", false), "tab_size"));
    CHECK(has(filter_settings(settings, "all", "tab_size", false), "tab_size"));
    const auto autosave = filter_settings(settings, "all", "autosave", false);
    REQUIRE(autosave.size() >= 2);
    CHECK(autosave.front()->key == "auto_save");
    CHECK(has(autosave, "auto_save_delay"));
    for (const std::string_view variant : {"auto save", "auto_save", "auto-save"})
        CHECK(filter_settings(settings, "all", variant, false) == autosave);
    CHECK(has(filter_settings(settings, "all", "automatically delay", false), "auto_save"));
    CHECK_FALSE(has(filter_settings(settings, "editing", "font", false), "font_face"));
    CHECK(filter_settings(settings, "all", "no-such-setting", false).empty());
    CHECK(filter_settings(settings, "all", std::string(513, 'a'), false).empty());
    CHECK(filter_settings(settings, "editing", " \t\n ", false).size() ==
          filter_settings(settings, "editing", "", false).size());
    config::SettingsSchema schema;
    schema.add({.key = "example",
                .title = "Размер шрифта",
                .category = "appearance",
                .default_value = 15});
    const config::Settings localized(schema);
    CHECK(filter_settings(localized, "all", "РАЗМЕР ШРИФТА", false).size() == 1);
}

TEST_CASE("settings search: exact names outrank prefixes, other name matches and descriptions") {
    config::SettingsSchema schema;
    schema.add({.key = "description_hit", .title = "Backup", .category = "appearance",
                .default_value = false, .description = "Auto save files"});
    schema.add({.key = "name_hit", .title = "Configure auto save", .category = "editing",
                .default_value = false});
    schema.add({.key = "auto_save_delay", .title = "Auto save delay", .category = "files",
                .default_value = false});
    schema.add({.key = "auto_save", .title = "Persistence", .category = "terminal",
                .default_value = false});
    const config::Settings settings(schema);
    for (const auto* query : {"autosave", "AUTO SAVE", "auto_save", "auto-save"}) {
        CAPTURE(query);
        const auto matches = filter_settings(settings, "all", query, false);
        REQUIRE(matches.size() == 4);
        CHECK(matches[0]->key == "auto_save");
        CHECK(matches[1]->key == "auto_save_delay");
        CHECK(matches[2]->key == "name_hit");
        CHECK(matches[3]->key == "description_hit");
    }
    const auto title = filter_settings(settings, "all", "Persistence", false);
    REQUIRE(title.size() == 1);
    CHECK(title.front()->key == "auto_save");
}

TEST_CASE(
    "modified settings: only user differences count, not project, language or explicit defaults") {
    config::Settings settings(config::builtin_schema());
    REQUIRE(settings.set_layer_text(config::Layer::kProject, R"({"tab_size":8,"word_wrap":true})",
                                    "project"));
    REQUIRE(settings.set_layer_text(config::Layer::kUser,
                                    R"({"font_size":15,"[cpp]":{"tab_size":3}})", "user"));
    CHECK(filter_settings(settings, "all", "", true).empty());
    REQUIRE(settings.set(config::Layer::kUser, "tab_size", 2));
    const auto changed = filter_settings(settings, "all", "", true);
    REQUIRE(changed.size() == 1);
    CHECK(changed.front()->key == "tab_size");
    CHECK(filter_settings(settings, "appearance", "", true).empty());
    REQUIRE(settings.set(config::Layer::kUser, "tab_size", 4));
    CHECK(filter_settings(settings, "all", "", true).empty());
}

TEST_CASE("settings layout: search, categories, list and details fit resized and scaled dialogs") {
    for (const float cell : {8.0F, 12.0F, 20.0F})
        for (const float width : {280.0F, 640.0F, 1200.0F})
            for (const float height : {240.0F, 400.0F, 800.0F}) {
                const render::Rect bounds{20, 30, width, height};
                const auto g = settings_dialog_layout(bounds, cell, cell * 2);
                CAPTURE(cell);
                CAPTURE(width);
                CAPTURE(height);
                for (const auto& rect :
                     {g.sidebar, g.search, g.modified, g.heading, g.list, g.details, g.footer}) {
                    CHECK(rect.x >= bounds.x);
                    CHECK(rect.y >= bounds.y);
                    CHECK(rect.right() <= bounds.right() + 0.01F);
                    CHECK(rect.bottom() <= bounds.bottom() + 0.01F);
                    CHECK(rect.w >= 0);
                    CHECK(rect.h >= 0);
                }
                CHECK(g.sidebar.right() < g.list.x);
                CHECK(g.search.right() < g.modified.x);
                CHECK(g.heading.bottom() <= g.list.y + 0.01F);
                CHECK(g.list.bottom() <= g.details.y + 0.01F);
                if (g.compact) CHECK(g.details.h == 0);
                CHECK(g.details.bottom() <= g.footer.y + 0.01F);
            }
}
