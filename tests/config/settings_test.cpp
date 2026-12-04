// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <fstream>
#include <limits>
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

TEST_CASE("settings: non-finite numbers cannot replace a valid value") {
    const SettingsSchema schema = test_schema();
    Settings settings(schema);
    REQUIRE(settings.set(Layer::kUser, "font_size", 18.0));
    for (const double value :
         {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
          -std::numeric_limits<double>::infinity()}) {
        const auto status = settings.set(Layer::kUser, "font_size", value);
        REQUIRE_FALSE(status);
        CHECK(status.error().message.find("finite") != std::string::npos);
        CHECK(settings.get_number("font_size") == 18.0);
    }
}

TEST_CASE("settings: whitespace modes validate and inherit per-language overrides") {
    Settings settings(builtin_schema());
    settings.set_known_languages({"plain", "make", "python"});
    CHECK(settings.get_string("draw_white_space") == "none");
    REQUIRE(settings.set_layer_text(Layer::kUser,
        R"({"draw_white_space":"selection","[make]":{"draw_white_space":"all"}})", "user"));
    CHECK(settings.get_string("draw_white_space", "plain") == "selection");
    CHECK(settings.get_string("draw_white_space", "make") == "all");
    REQUIRE(settings.set_layer_text(Layer::kProject,
        R"({"[python]":{"draw_white_space":"all"}})", "project"));
    CHECK(settings.get_string("draw_white_space", "python") == "all");
    CHECK_FALSE(settings.set(Layer::kUser, "draw_white_space", "sometimes"));
    CHECK(settings.get_string("draw_white_space", "plain") == "selection");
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

TEST_CASE("settings: clean installation keeps automatic language and Git features disabled") {
    Settings settings(builtin_schema());
    for (const auto* key : {"syntax_highlighting", "git", "lsp", "auto_complete", "signature_help",
                            "auto_match_enabled", "indent_brackets", "smart_indent"}) {
        CAPTURE(key);
#if B3ED_WITH_TOOLS
        CHECK_FALSE(settings.get_bool(key));
        REQUIRE(settings.set(Layer::kUser, key, true));
        CHECK(settings.get_bool(key));
#else
        if (std::string_view(key) == "auto_complete") {
            REQUIRE(settings.set(Layer::kUser, key, true));
        } else {
            CHECK_FALSE(builtin_schema().find(key));
            CHECK_FALSE(settings.set(Layer::kUser, key, true));
        }
#endif
    }
    CHECK(settings.get_bool("auto_indent"));
    CHECK(settings.get_bool("hot_exit"));
    CHECK(settings.get_bool("remember_open_files"));
    CHECK(settings.get_bool("plugins"));
}

TEST_CASE("settings: per-language sections") {
    SettingsSchema schema;
    schema.add({.key = "tab_size", .default_value = 4, .description = "Tab width.", .min = 1, .max = 16, .per_language = true});
    schema.add({.key = "word_wrap", .default_value = false, .description = "Wrap.", .per_language = true});
    schema.add({.key = "font_size", .default_value = 15.0, .description = "Font size."});
    Settings s(schema);
    s.set_known_languages({"plain", "c", "cpp", "python"});

    std::vector<std::vector<std::string>> changes;
    auto conn = s.on_change().connect([&](const std::vector<std::string>& keys) { changes.push_back(keys); });
    REQUIRE(s.set_layer_text(Layer::kUser, R"({
        "tab_size": 8,
        "[python]": { "tab_size": 4, "word_wrap": true },
        "[c][cpp]": { "tab_size": 2 },
        "[cpp]": { "word_wrap": true },
    })", "settings.json"));
    CHECK(s.diagnostics().empty());
    CHECK(s.get_int("tab_size") == 8);          // без языка — общее значение
    CHECK(s.get_int("tab_size", "go") == 8);    // язык без секции — тоже
    CHECK(s.get_int("tab_size", "python") == 4);
    CHECK(s.get_bool("word_wrap", "python"));
    CHECK(s.get_int("tab_size", "c") == 2);
    CHECK(s.get_int("tab_size", "cpp") == 2);   // секции "[c][cpp]" и "[cpp]" сливаются
    CHECK(s.get_bool("word_wrap", "cpp"));
    CHECK_FALSE(s.get_bool("word_wrap", "c"));
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == std::vector<std::string>{"tab_size", "word_wrap"});

    // Секция языка главнее общего значения и более позднего слоя (как в VS Code).
    REQUIRE(s.set(Layer::kCommandLine, "tab_size", json::Value(3)));
    CHECK(s.get_int("tab_size") == 3);
    CHECK(s.get_int("tab_size", "python") == 4);

    // Изменилась только секция языка — уведомление о ключе всё равно приходит.
    changes.clear();
    REQUIRE(s.set_layer_text(Layer::kUser, R"({ "tab_size": 8, "[python]": { "tab_size": 2, "word_wrap": true },
                                               "[c][cpp]": { "tab_size": 2 }, "[cpp]": { "word_wrap": true } })",
                             "settings.json"));
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == std::vector<std::string>{"tab_size"});
    // Секцию убрали — значение для языка вернулось к общему.
    changes.clear();
    REQUIRE(s.set_layer_text(Layer::kUser, R"({ "tab_size": 8 })", "settings.json"));
    CHECK(s.get_int("tab_size", "python") == 3);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == std::vector<std::string>{"tab_size", "word_wrap"});
}

TEST_CASE("settings: per-language mistakes are reported, the rest applies") {
    SettingsSchema schema;
    schema.add({.key = "tab_size", .default_value = 4, .description = "Tab width.", .min = 1, .max = 16, .per_language = true});
    schema.add({.key = "font_size", .default_value = 15.0, .description = "Font size."});
    Settings s(schema);
    s.set_known_languages({"cpp", "python"});
    REQUIRE(s.set_layer_text(Layer::kUser, R"({
        "[pyhton]": { "tab_size": 2 },
        "[cpp]": { "font_size": 20, "tab_siz": 3, "tab_size": 99 },
        "[python]": { "tab_size": 6 },
        "[Py thon]": {},
        "[cpp]x": {},
        "[c]": 5,
    })", "settings.json"));
    CHECK(s.get_int("tab_size", "python") == 6);
    CHECK(s.get_int("tab_size", "cpp") == 4);
    CHECK(s.get_number("font_size", "cpp") == 15.0);
    CHECK(has_diag(s, R"(unknown language "pyhton" (did you mean "python"?))"));
    CHECK(has_diag(s, R"("font_size" cannot be set per language)"));
    CHECK(has_diag(s, R"(unknown setting "tab_siz" (did you mean "tab_size"?))"));
    CHECK(has_diag(s, R"("tab_size": must be between 1 and 16)"));
    CHECK(has_diag(s, R"("[Py thon]": expected a language section)"));
    CHECK(has_diag(s, R"("[cpp]x": expected a language section)"));
    CHECK(has_diag(s, R"("[c]": expected an object of settings)"));
    CHECK(schema.default_settings_text().find("Tab width. [per language]") != std::string::npos);
    CHECK(schema.default_settings_text().find("Font size. [per language]") == std::string::npos);
}

TEST_CASE("settings: project layer between the user file and the command line") {
    SettingsSchema schema;
    schema.add({.key = "tab_size", .default_value = 4, .description = "Tab width.", .min = 1, .max = 16, .per_language = true});
    Settings s(schema);
    test::TempDir dir;
    const auto project = dir.path() / ".b3ed" / "settings.json";
    REQUIRE(s.set_layer_text(Layer::kUser, R"({ "tab_size": 8, "[python]": { "tab_size": 6 } })", "user"));
    CHECK(s.load_file(Layer::kProject, project));  // нет файла — пустой слой
    CHECK(s.get_int("tab_size") == 8);
    std::filesystem::create_directories(project.parent_path());
    { std::ofstream(project) << R"({ "tab_size": 2, "[python]": { "tab_size": 3 } })"; }
    REQUIRE(s.load_file(Layer::kProject, project));
    CHECK(s.get_int("tab_size") == 2);           // проект — поверх пользователя
    CHECK(s.get_int("tab_size", "python") == 3);
    REQUIRE(s.set(Layer::kCommandLine, "tab_size", 5));
    CHECK(s.get_int("tab_size") == 5);           // командная строка — поверх проекта
    s.clear_layer(Layer::kProject);              // папку закрыли
    CHECK(s.get_int("tab_size", "python") == 6);
}

TEST_CASE("settings: user-only settings are refused in project settings") {
    SettingsSchema schema;
    schema.add({.key = "lsp_servers", .default_value = json::Object{}, .description = "Servers.", .user_only = true});
    Settings s(schema);
    REQUIRE(s.set_layer_text(Layer::kProject, R"({ "lsp_servers": { "evil": { "command": ["rm"] } } })", "proj"));
    CHECK(s.get("lsp_servers").as_object()->empty());
    CHECK(has_diag(s, R"("lsp_servers" can only be set in your user settings.json)"));
    REQUIRE(s.set_layer_text(Layer::kUser, R"({ "lsp_servers": { "zls": false } })", "user"));
    CHECK(s.get("lsp_servers").as_object()->size() == 1);
}
TEST_CASE("settings: discovered languages revalidate stored sections without losing layers") {
    Settings settings(builtin_schema());
    settings.set_known_languages({"plain", "python"});
    REQUIRE(settings.set_layer_text(Layer::kUser, R"({"tab_size":4,"[demo]":{"tab_size":2}})", "user"));
    REQUIRE(settings.set_layer_text(Layer::kProject, R"({"[demo]":{"tab_size":3},"plugins":false})", "project"));
    REQUIRE(settings.set(Layer::kCommandLine, "font_size", 19));
    CHECK(settings.get_int("tab_size", "demo") == 4);
    int notifications = 0;
    const auto connection = settings.on_change().connect([&](const auto&) { ++notifications; });
    settings.set_known_languages({"plain", "python", "demo"});
    CHECK(notifications == 1); CHECK(settings.get_int("tab_size", "demo") == 3);
    CHECK(settings.get_int("font_size") == 19); CHECK(settings.get_bool("plugins"));
    settings.clear_layer(Layer::kProject);
    settings.set_known_languages({"plain", "python"});
    settings.set_known_languages({"plain", "python", "demo"});
    CHECK(settings.get_int("tab_size", "demo") == 2);
    CHECK_FALSE(has_diag(settings, "unknown language"));
}

#if B3ED_WITH_TOOLS
TEST_CASE("settings: terminal programs are user-only and scrollback is bounded") {
    Settings settings(builtin_schema());
    REQUIRE(settings.set_layer_text(Layer::kProject, R"({"terminal_shell":["evil"]})", "project"));
    REQUIRE(settings.get("terminal_shell").as_array());
    CHECK(settings.get("terminal_shell").as_array()->empty());
    REQUIRE(settings.set_layer_text(Layer::kUser, R"({"terminal_shell":["/bin/sh","-i"],"terminal_scrollback":200})", "user"));
    CHECK(settings.get_strings("terminal_shell") == std::vector<std::string>{"/bin/sh", "-i"});
    CHECK(settings.get_int("terminal_scrollback") == 200);
    CHECK_FALSE(settings.set(Layer::kUser, "terminal_scrollback", 10001));
}
#endif
TEST_CASE("settings: Lua activation and disabled plugins are user-only") {
    Settings settings(builtin_schema());
    REQUIRE(settings.set_layer_text(Layer::kUser, R"({"plugins":false,"disabled_plugins":["demo"]})", "user"));
    REQUIRE(settings.set_layer_text(Layer::kProject, R"({"plugins":true,"disabled_plugins":[]})", "project"));
    CHECK_FALSE(settings.get_bool("plugins"));
    CHECK(settings.get_strings("disabled_plugins") == std::vector<std::string>{"demo"});
    CHECK(has_diag(settings, R"("plugins" can only be set in your user settings.json)"));
    CHECK(has_diag(settings, R"("disabled_plugins" can only be set in your user settings.json)"));
}

TEST_CASE("settings: color themes are user preferences and ignore project overrides") {
    Settings settings(builtin_schema());
    REQUIRE(settings.set_layer_text(Layer::kUser, R"({"color_theme":"light"})", "user"));
    REQUIRE(settings.set_layer_text(Layer::kProject, R"({"color_theme":"project.json"})", "project"));
    CHECK(settings.get_string("color_theme") == "light");
    CHECK(has_diag(settings, R"("color_theme" can only be set in your user settings.json)"));
}

TEST_CASE("settings: file icon theme is a user preference") {
    Settings settings(builtin_schema());
    CHECK(settings.get_string("icon_theme") == "builtin");
    REQUIRE(settings.set_layer_text(Layer::kUser, R"({"icon_theme":"none"})", "user"));
    REQUIRE(settings.set_layer_text(Layer::kProject, R"({"icon_theme":"project.json"})", "project"));
    CHECK(settings.get_string("icon_theme") == "none");
    CHECK(has_diag(settings, R"("icon_theme" can only be set in your user settings.json)"));
}

TEST_CASE("settings: user preferences stay independent of project, language and command-line values") {
    Settings settings(builtin_schema());
    settings.set_known_languages({"cpp"});
    REQUIRE(settings.set_layer_text(Layer::kUser, R"({"tab_size":2,"[cpp]":{"tab_size":3}})", "user"));
    REQUIRE(settings.set_layer_text(Layer::kProject, R"({"tab_size":6})", "project"));
    REQUIRE(settings.set(Layer::kCommandLine, "tab_size", 8));
    CHECK(settings.user_value("tab_size").as_integer() == 2);
    CHECK(settings.get_int("tab_size") == 8);
    CHECK(settings.get_int("tab_size", "cpp") == 3);
    CHECK(settings.user_value("font_size").as_number() == 15.0);
#if B3ED_WITH_TOOLS
    CHECK_FALSE(settings.get_bool("lsp"));
    CHECK_FALSE(settings.get_bool("git_blame_status_bar"));
    REQUIRE(settings.set(Layer::kUser, "lsp", true));
    CHECK(settings.get_bool("lsp"));
#endif
}

TEST_CASE("settings: icon theme overrides remain user-only") {
    Settings settings(builtin_schema());
    REQUIRE(settings.set_layer_text(Layer::kUser, R"({"icon_theme_overrides":{"file":"source"}})", "user"));
    REQUIRE(settings.set_layer_text(Layer::kProject, R"({"icon_theme_overrides":{"file":"image"}})", "project"));
    REQUIRE(settings.get("icon_theme_overrides").as_object());
    CHECK(*settings.get("icon_theme_overrides").as_object()->find("file")->as_string() == "source");
    CHECK(has_diag(settings, R"("icon_theme_overrides" can only be set in your user settings.json)"));
}

TEST_CASE(
    "settings: value origins follow language and layer precedence, including equal overrides") {
    Settings settings(builtin_schema());
    CHECK_FALSE(settings.origin("tab_size").layer);
    CHECK_FALSE(settings.origin("tab_size", "cpp").language);
    REQUIRE(
        settings.set_layer_text(Layer::kUser, R"({"tab_size":2,"[cpp]":{"tab_size":3}})", "user"));
    REQUIRE(settings.set_layer_text(Layer::kProject, R"({"tab_size":4})", "project"));
    CHECK(settings.get_int("tab_size") == 4);
    CHECK(settings.origin("tab_size").layer == Layer::kProject);
    CHECK_FALSE(settings.origin("tab_size").language);
    REQUIRE(settings.set(Layer::kCommandLine, "tab_size", 8));
    CHECK(settings.origin("tab_size").layer == Layer::kCommandLine);
    CHECK(settings.get_int("tab_size", "cpp") == 3);
    CHECK(settings.origin("tab_size", "cpp").layer == Layer::kUser);
    CHECK(settings.origin("tab_size", "cpp").language);
    REQUIRE(settings.set_layer_text(Layer::kProject, R"({"[cpp]":{"tab_size":3}})", "project"));
    CHECK(settings.get_int("tab_size", "cpp") == 3);
    CHECK(settings.origin("tab_size", "cpp").layer == Layer::kProject);
    CHECK(settings.origin("tab_size", "cpp").language);
    settings.clear_layer(Layer::kProject);
    CHECK(settings.origin("tab_size", "cpp").layer == Layer::kUser);
    CHECK(settings.origin("font_size", "cpp").layer == std::nullopt);
    CHECK_FALSE(settings.origin("font_size", "cpp").language);
}
