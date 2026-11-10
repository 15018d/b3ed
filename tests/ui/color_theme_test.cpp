// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <condition_variable>
#include <fstream>
#include <mutex>

#include "tests/temp_dir.hpp"
#include "platform/fs.hpp"
#include "app/theme_service.hpp"

using namespace b3ed;
using namespace b3ed::ui;
using namespace b3ed::app;
namespace {
struct Loader {
    std::mutex mutex;
    std::condition_variable condition;
    ThemeService service{[this] {
        const std::scoped_lock lock(mutex);
        condition.notify_all();
    }};
    std::optional<ThemeService::Ready> wait() {
        std::optional<ThemeService::Ready> ready;
        std::unique_lock lock(mutex);
        condition.wait_for(lock, std::chrono::seconds(3), [&] {
            ready = service.take();
            return ready.has_value();
        });
        return ready;
    }
};
}
TEST_CASE("theme: built-in JSON palettes cover dark and light surfaces") {
    const auto dark = parse_color_theme(builtin_color_theme_text("dark"));
    const auto light = parse_color_theme(builtin_color_theme_text("light"));
    REQUIRE(dark);
    REQUIRE(light);
    CHECK(dark->colors.background.r < dark->colors.text.r);
    CHECK(light->colors.background.r > light->colors.text.r);
    CHECK(light->colors.panel_input_background.r == 1);
    CHECK(light->colors.terminal.background == 0xFFFFFF);
    CHECK(dark->colors.terminal == terminal::Palette{});
    CHECK(light->colors.syntax[static_cast<std::size_t>(Style::kKeyword)].r != light->colors.text.r);
}
TEST_CASE("theme: sparse overrides inherit a complete built-in palette") {
    const auto theme = parse_color_theme(R"({"base":"light", "name":"My theme",
        "colors":{"text":"#123456","selection":"#AABBCC80"},
        "syntax":{"keyword":"#fedcba"},"terminal":{"foreground":"#112233"}})");
    REQUIRE(theme);
    CHECK(theme->name == "My theme");
    CHECK(theme->colors.background.r == 1);
    CHECK(theme->colors.text.r == doctest::Approx(18.0 / 255));
    CHECK(theme->colors.syntax[0].g == theme->colors.text.g);
    CHECK(theme->colors.selection.a == doctest::Approx(128.0 / 255));
    CHECK(theme->colors.syntax[static_cast<std::size_t>(Style::kKeyword)].r == doctest::Approx(254.0 / 255));
    CHECK(theme->colors.terminal.foreground == 0x112233);
    CHECK(theme->colors.terminal.background == 0xFFFFFF);
}
TEST_CASE("theme: schema errors reject the entire document") {
    for (const auto text : {"[]", "{", R"({"base":"missing"})", R"({"name":""})",
         R"({"name":"bad\nname"})", R"({"colours":{}})", R"({"colors":[]})",
         R"({"colors":{"bakground":"#123456"}})", R"({"colors":{"text":"red"}})",
         R"({"colors":{"text":"#12GG56"}})", R"({"colors":{"text":42}})",
         R"({"syntax":{"function.method":"#123456"}})", R"({"terminal":{"palette":[]}})",
         R"({"terminal":{"background":"#12345680"}})", R"({"terminal":{"unknown":"#000000"}})"})
        CHECK_FALSE(parse_color_theme(text));
    CHECK_FALSE(parse_color_theme(std::string(256 * 1024 + 1, ' ')));
    CHECK_FALSE(parse_color_theme(std::string("{\"name\":\"\xFF\"}")));
}
TEST_CASE("theme: explicit syntax default overrides the ordinary text color") {
    const auto theme = parse_color_theme(R"({"colors":{"text":"#123456"},"syntax":{"default":"#ABCDEF"}})");
    REQUIRE(theme);
    CHECK(theme->colors.syntax[0].r == doctest::Approx(171.0 / 255));
    CHECK(theme->colors.syntax[static_cast<std::size_t>(Style::kVariable)].r == theme->colors.text.r);
}
TEST_CASE("theme loader: catalog, UTF-8 names and relative paths") {
    const test::TempDir dir;
    std::filesystem::create_directories(dir.path() / "themes");
    std::ofstream(dir.path() / "themes" / fs::from_utf8("светлая.json")) << R"({"base":"light","name":"Custom"})";
    std::ofstream(dir.path() / "themes" / "ignored.txt") << "x";
    Loader loader;
    loader.service.submit("themes/светлая.json", dir.path());
    const auto ready = loader.wait();
    REQUIRE(ready);
    REQUIRE(ready->theme);
    CHECK(ready->theme->name == "Custom");
    REQUIRE(ready->choices.size() == 3);
    CHECK(ready->choices[2].id == "themes/светлая.json");
    CHECK_FALSE(color_theme_path("dark", dir.path()));
    CHECK_FALSE(color_theme_path("relative.json", {}));
    CHECK(color_theme_path("themes/светлая.json", dir.path()) == dir.path() / "themes" / fs::from_utf8("светлая.json"));
}
TEST_CASE("theme loader: reload failure is reported and a subsequent valid edit recovers") {
    const test::TempDir dir;
    Loader loader;
    loader.service.submit("missing.json", dir.path());
    auto ready = loader.wait();
    REQUIRE(ready);
    CHECK_FALSE(ready->theme);
    std::ofstream(dir.path() / "missing.json") << R"({"base":"light"})";
    loader.service.submit("missing.json", dir.path());
    ready = loader.wait();
    REQUIRE(ready);
    REQUIRE(ready->theme);
    CHECK(ready->theme->colors.background.r == 1);
    std::ofstream(dir.path() / "missing.json") << "{";
    loader.service.submit("missing.json", dir.path());
    ready = loader.wait();
    REQUIRE(ready);
    CHECK_FALSE(ready->theme);
}
TEST_CASE("theme loader: newest request wins and oversized files are rejected") {
    const test::TempDir dir;
    std::ofstream(dir.path() / "large.json") << std::string(256 * 1024 + 1, ' ');
    Loader loader;
    loader.service.submit("large.json", dir.path());
    auto ready = loader.wait();
    REQUIRE(ready);
    CHECK_FALSE(ready->theme);
    for (int i = 0; i < 40; ++i) loader.service.submit("dark", dir.path());
    const auto sequence = loader.service.submit("light", dir.path());
    ready = loader.wait();
    REQUIRE(ready);
    CHECK(ready->sequence == sequence);
    REQUIRE(ready->theme);
    CHECK(ready->theme->colors.terminal.background == 0xFFFFFF);
}

TEST_CASE("theme loader: icon catalog and color errors are independent") {
    const test::TempDir dir;
    std::filesystem::create_directories(dir.path() / "icon_themes");
    const auto filename = fs::from_utf8("иконки.json");
    std::ofstream(dir.path() / "icon_themes" / filename)
        << R"({"file_names":{"special":"image"}})";
    Loader loader;
    loader.service.submit("missing-color.json", dir.path(), "icon_themes/иконки.json");
    const auto ready = loader.wait();
    REQUIRE(ready);
    CHECK_FALSE(ready->theme);
    REQUIRE(ready->icons);
    CHECK(ready->icons->icon_for("special", false, false)->symbol == BuiltinIcon::Image);
    REQUIRE(ready->icon_choices.size() == 3);
    CHECK(ready->icon_choices[2].id == "icon_themes/иконки.json");
    CHECK_FALSE(icon_theme_path("builtin", dir.path()));
    CHECK_FALSE(icon_theme_path("none", dir.path()));
    CHECK(icon_theme_path("icon_themes/иконки.json", dir.path()) == dir.path() / "icon_themes" / filename);
}
TEST_CASE("theme loader: malformed icons preserve a valid color result and disabling succeeds") {
    const test::TempDir dir;
    std::ofstream(dir.path() / "bad-icons.json") << R"({"file":"missing"})";
    Loader loader;
    loader.service.submit("light", dir.path(), "bad-icons.json");
    auto ready = loader.wait();
    REQUIRE(ready);
    REQUIRE(ready->theme);
    CHECK_FALSE(ready->icons);
    loader.service.submit("light", dir.path(), "none");
    ready = loader.wait();
    REQUIRE(ready);
    REQUIRE(ready->icons);
    CHECK_FALSE(ready->icons->enabled);
    CHECK_FALSE(ready->icons->icon_for("a.cpp", false, false));
}
TEST_CASE("theme loader: latest combined color and icon request wins") {
    const test::TempDir dir;
    Loader loader;
    for (int i = 0; i < 30; ++i) loader.service.submit("dark", dir.path(), "builtin");
    const auto sequence = loader.service.submit("light", dir.path(), "none");
    const auto ready = loader.wait();
    REQUIRE(ready);
    CHECK(ready->sequence == sequence);
    REQUIRE(ready->theme);
    REQUIRE(ready->icons);
    CHECK(ready->theme->colors.background.r == 1);
    CHECK_FALSE(ready->icons->enabled);
}
