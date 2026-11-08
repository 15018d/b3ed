// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <fstream>
#include <string>
#include <vector>

#include "config/settings.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::config;

namespace {

SettingsSchema test_schema() {
    SettingsSchema s;
    s.add({.key = "tab_size", .default_value = 4, .description = "Tab width.", .min = 1, .max = 16});
    s.add({.key = "font_size", .default_value = 15.0, .description = "Font size.", .min = 4, .max = 200});
    s.add({.key = "word_wrap", .default_value = false, .description = "Wrap lines."});
    s.add({.key = "theme", .default_value = "dark", .description = "Theme.", .choices = {"dark", "light"}});
    s.add({.key = "rulers", .default_value = json::Array{}, .description = "Vertical rulers.\nColumns."});
    return s;
}

bool has_diag(const Settings& s, std::string_view fragment) {
    for (const auto& d : s.diagnostics())
        if (d.find(fragment) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST_CASE("settings: defaults and layers") {
    const SettingsSchema schema = test_schema();
    Settings s(schema);
    CHECK(s.get_int("tab_size") == 4);
    CHECK(s.get_number("font_size") == 15.0);
    CHECK_FALSE(s.get_bool("word_wrap"));
    CHECK(s.get_string("theme") == "dark");

    REQUIRE(s.set_layer_text(Layer::kUser, R"({
        // пользовательские настройки
        "tab_size": 2,
        "font_size": 18,      // целое подходит для числа
        "word_wrap": true,
    })", "settings.json"));
    CHECK(s.get_int("tab_size") == 2);
    CHECK(s.get_number("font_size") == 18.0);
    CHECK(s.get_bool("word_wrap"));
    CHECK(s.diagnostics().empty());

    REQUIRE(s.set(Layer::kCommandLine, "font_size", 30.0));  // командная строка перекрывает файл
    CHECK(s.get_number("font_size") == 30.0);
    s.clear_layer(Layer::kCommandLine);
    CHECK(s.get_number("font_size") == 18.0);
    s.clear_layer(Layer::kUser);
    CHECK(s.get_int("tab_size") == 4);
}

TEST_CASE("settings: validation skips bad keys but applies the rest") {
    const SettingsSchema schema = test_schema();
    Settings s(schema);
    REQUIRE(s.set_layer_text(Layer::kUser, R"({
        "tab_szie": 8,
        "tab_size": "wide",
        "font_size": 1000,
        "theme": "neon",
        "word_wrap": true,
        "tab_size": 3.0
    })", "user.json"));
    CHECK(s.get_bool("word_wrap"));     // корректный ключ применился
    CHECK(s.get_int("tab_size") == 3);  // повторный ключ: последний (3.0 — целое) победил
    CHECK(s.get_number("font_size") == 15.0);
    CHECK(s.get_string("theme") == "dark");
    CHECK(has_diag(s, R"(user.json: unknown setting "tab_szie" (did you mean "tab_size"?))"));
    CHECK(has_diag(s, R"("font_size": must be between 4 and 200)"));
    CHECK(has_diag(s, R"("theme": must be one of "dark", "light")"));
    CHECK(s.diagnostics().size() == 3);

    CHECK_FALSE(s.set(Layer::kCommandLine, "tab_size", true));
    CHECK_FALSE(s.set(Layer::kCommandLine, "nope", 1));
    CHECK(has_diag(s, "tab_szie"));  // диагностика пользовательского слоя не затёрта
}

TEST_CASE("settings: a syntax error keeps the previous values") {
    const SettingsSchema schema = test_schema();
    Settings s(schema);
    REQUIRE(s.set_layer_text(Layer::kUser, R"({"tab_size": 2})", "settings.json"));
    const Status st = s.set_layer_text(Layer::kUser, R"({"tab_size": 8,,})", "settings.json");
    REQUIRE_FALSE(st);
    CHECK(st.error().message.starts_with("settings.json:1:16:"));
    CHECK(s.get_int("tab_size") == 2);  // опечатка в файле не откатила настройку
    CHECK_FALSE(s.set_layer_text(Layer::kUser, "[1, 2]", "settings.json"));
}

TEST_CASE("settings: change notifications list only changed keys") {
    const SettingsSchema schema = test_schema();
    Settings s(schema);
    std::vector<std::vector<std::string>> events;
    Connection c = s.on_change().connect([&](const std::vector<std::string>& keys) { events.push_back(keys); });

    REQUIRE(s.set_layer_text(Layer::kUser, R"({"tab_size": 2, "theme": "dark"})", "u"));
    REQUIRE(events.size() == 1);
    CHECK(events[0] == std::vector<std::string>{"tab_size"});  // theme = значению по умолчанию — не изменение

    REQUIRE(s.set_layer_text(Layer::kUser, R"({"tab_size": 2, "theme": "dark"})", "u"));
    CHECK(events.size() == 1);  // ничего не изменилось — нет события

    REQUIRE(s.set(Layer::kCommandLine, "tab_size", 2));
    CHECK(events.size() == 1);  // тот же итог
    s.clear_layer(Layer::kUser);
    CHECK(events.size() == 1);  // командная строка всё ещё даёт 2
    s.clear_layer(Layer::kCommandLine);
    REQUIRE(events.size() == 2);
    CHECK(events[1] == std::vector<std::string>{"tab_size"});
}

TEST_CASE("settings: user file loading") {
    const SettingsSchema schema = test_schema();
    Settings s(schema);
    test::TempDir dir;
    const auto path = dir.path() / "settings.json";
    CHECK(s.load_user_file(path));  // нет файла — не ошибка
    { std::ofstream(path) << R"({"tab_size": 6})"; }
    REQUIRE(s.load_user_file(path));
    CHECK(s.get_int("tab_size") == 6);
}

TEST_CASE("settings: generated default file documents and roundtrips the schema") {
    const SettingsSchema schema = test_schema();
    const std::string text = schema.default_settings_text();
    CHECK(text.find("    // Vertical rulers.\n    // Columns.\n    \"rulers\": []") != std::string::npos);
    auto parsed = json::parse(text);
    REQUIRE(parsed);  // JSONC с комментариями читается нашим же парсером
    const json::Object& o = *parsed->as_object();
    CHECK(o.size() == schema.all().size());
    for (const SettingSpec& spec : schema.all()) CHECK(*o.find(spec.key) == spec.default_value);

    // Встроенная схема b3ed: значения по умолчанию проходят собственную проверку.
    for (const SettingSpec& spec : builtin_schema().all())
        CHECK_MESSAGE(SettingsSchema::validate(spec, spec.default_value).empty(), spec.key);
    REQUIRE(json::parse(builtin_schema().default_settings_text()));
}
