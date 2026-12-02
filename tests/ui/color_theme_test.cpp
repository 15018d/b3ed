// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <condition_variable>
#include <fstream>
#include <mutex>

#include "tests/temp_dir.hpp"
#include "platform/fs.hpp"
#include "app/theme_service.hpp"
#include "ui/file_icon_painter.hpp"
#include "ui/icon_glyph.hpp"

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
TEST_CASE("theme: shipped palettes load from their IDs and can be used as bases") {
    const auto expected = std::array{
        std::pair{"dracula", "Dracula"},
        std::pair{"one-dark", "One Dark"},
        std::pair{"nord", "Nord"},
        std::pair{"catppuccin-mocha", "Catppuccin Mocha"},
        std::pair{"catppuccin-latte", "Catppuccin Latte"},
    };
    for (const auto& [id, label] : expected) {
        CAPTURE(id);
        CHECK(is_builtin_color_theme(id));
        CHECK_FALSE(color_theme_path(id, "/settings"));
        const auto parsed = parse_color_theme(builtin_color_theme_text(id));
        REQUIRE(parsed);
        CHECK(parsed->name == label);
        const auto derived = parse_color_theme(std::string("{\"base\":\"") + id + "\"}");
        REQUIRE(derived);
        CHECK(derived->colors.terminal.background == parsed->colors.terminal.background);
    }
    CHECK_FALSE(is_builtin_color_theme("unknown-theme"));
}

TEST_CASE("theme: sparse overrides inherit a complete built-in palette") {
    const auto theme = parse_color_theme(R"({"base":"light", "name":"My theme",
        "colors":{"text":"#123456","selection":"#AABBCC80","whitespace":"#345678"},
        "syntax":{"keyword":"#fedcba"},"terminal":{"foreground":"#112233"}})");
    REQUIRE(theme);
    CHECK(theme->name == "My theme");
    CHECK(theme->colors.background.r == 1);
    CHECK(theme->colors.text.r == doctest::Approx(18.0 / 255));
    CHECK(theme->colors.syntax[0].g == theme->colors.text.g);
    CHECK(theme->colors.selection.a == doctest::Approx(128.0 / 255));
    CHECK(theme->colors.whitespace.r == doctest::Approx(52.0 / 255));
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
    REQUIRE(ready->choices.size() == std::size_t{1} + builtin_color_theme_ids().size());
    CHECK(ready->choices.back().id == "themes/светлая.json");
    CHECK_FALSE(color_theme_path("dark", dir.path()));
    CHECK_FALSE(color_theme_path("relative.json", {}));
    CHECK(color_theme_path("themes/светлая.json", dir.path()) == dir.path() / "themes" / fs::from_utf8("светлая.json"));
}

TEST_CASE("theme loader: font catalog is requested on demand and follows the current generation") {
    Loader loader;
    loader.service.submit("dark", {}, "builtin", 15, json::Object{}, {}, true);
    auto ready = loader.wait();
    REQUIRE(ready);
    REQUIRE(ready->fonts);
    REQUIRE(*ready->fonts);
    loader.service.submit("dark", {}, "builtin", 15, json::Object{}, {}, true);
    const auto latest = loader.service.submit("light", {});
    ready = loader.wait();
    REQUIRE(ready);
    CHECK(ready->sequence == latest);
    CHECK_FALSE(ready->fonts);
    REQUIRE(ready->theme);
    CHECK(ready->theme->colors.background.r == 1);
}
TEST_CASE("theme loader: preview success and failure preserve the configured color result") {
    const test::TempDir dir;
    std::ofstream(dir.path() / "preview.json") << R"({"base":"light"})";
    std::ofstream(dir.path() / "broken.json") << "{";
    Loader loader;
    for (const auto* id : {"preview.json", "broken.json", "missing.json"}) {
        CAPTURE(id);
        loader.service.submit("dark", dir.path(), "builtin", 15, json::Object{}, {}, false, id);
        const auto ready = loader.wait();
        REQUIRE(ready);
        REQUIRE(ready->theme);
        CHECK(ready->theme->colors.terminal.background == 0x1E1F22);
        REQUIRE(ready->preview);
        CHECK(ready->preview->id == id);
        if (std::string_view(id) == "preview.json") {
            REQUIRE(ready->preview->theme);
            CHECK(ready->preview->theme->colors.terminal.background == 0xFFFFFF);
        } else {
            CHECK_FALSE(ready->preview->theme);
        }
    }
}
TEST_CASE("theme loader: a newer request can replace or cancel a pending preview") {
    Loader loader;
    for (int i = 0; i < 20; ++i)
        loader.service.submit("dark", {}, "builtin", 15, json::Object{}, {}, false, "light");
    const auto cancelled = loader.service.submit("dark", {});
    auto ready = loader.wait();
    REQUIRE(ready);
    CHECK(ready->sequence == cancelled);
    CHECK_FALSE(ready->preview);

    loader.service.submit("dark", {}, "builtin", 15, json::Object{}, {}, false, "light");
    const auto replaced = loader.service.submit("dark", {}, "builtin", 15, json::Object{}, {}, false, "nord");
    ready = loader.wait();
    REQUIRE(ready);
    CHECK(ready->sequence == replaced);
    REQUIRE(ready->preview);
    CHECK(ready->preview->id == "nord");
    REQUIRE(ready->preview->theme);
    CHECK(ready->preview->theme->colors.terminal.background ==
          builtin_color_theme("nord").colors.terminal.background);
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

namespace {
void symbol_font(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    const auto data = builtin_icon_font_data();
    std::ofstream(path, std::ios::binary).write(data.data(), static_cast<std::streamsize>(data.size()));
}
}
TEST_CASE("theme loader: custom font glyphs are rasterized and shared in the background") {
    const test::TempDir dir;
    symbol_font(dir.path() / "icon_themes/fonts/symbols.ttf");
    std::ofstream(dir.path() / "icon_themes/custom.json") << R"({
        "fonts":{"symbols":{"path":"fonts/symbols.ttf"}},
        "icons":{"star":{"font":"symbols","glyph":"U+F005","fallback":"source"},
                 "same":{"font":"symbols","glyph":"\uf005","color":"#123456"}},
        "file_names":{"special":"star"}})";
    Loader loader;
    loader.service.submit("light", dir.path(), "icon_themes/custom.json", 15);
    auto ready = loader.wait();
    REQUIRE(ready);
    REQUIRE(ready->icons);
    const auto first = ready->icons->icons.at("star").raster;
    REQUIRE(first);
    CHECK(first == ready->icons->icons.at("same").raster);
    CHECK(first->size_px == 15);
    CHECK(first->glyph == 0xF005);
    CHECK(first->bitmap.width > 0);
    CHECK(first->bitmap.height > 0);
    const auto pixels = first->bitmap.pixels;
    loader.service.submit("light", dir.path(), "icon_themes/custom.json", 30);
    ready = loader.wait();
    REQUIRE(ready);
    REQUIRE(ready->icons);
    const auto resized = ready->icons->icons.at("star").raster;
    REQUIRE(resized);
    CHECK(resized->size_px == 30);
    CHECK(resized->resource != first->resource);
    CHECK(resized->bitmap.height > first->bitmap.height);
    CHECK(first->bitmap.pixels == pixels);
}
TEST_CASE("theme loader: overrides use settings-relative font paths and preserve inherited metadata") {
    const test::TempDir dir;
    symbol_font(dir.path() / "icon_themes/fonts/pack.ttf");
    symbol_font(dir.path() / "override.ttf");
    std::ofstream(dir.path() / "icon_themes/custom.json") << R"({
        "fonts":{"symbols":{"path":"fonts/pack.ttf"}},
        "icons":{"star":{"font":"symbols","glyph":"U+F005"}}})";
    Loader loader;
    const auto metadata_only = json::parse(R"({"fonts":{"symbols":{"face_index":0}}})");
    REQUIRE(metadata_only);
    loader.service.submit("dark", dir.path(), "icon_themes/custom.json", 15, *metadata_only);
    auto ready = loader.wait();
    REQUIRE(ready);
    REQUIRE(ready->icons);
    REQUIRE(ready->icons->icons.at("star").raster);
    std::filesystem::remove(dir.path() / "icon_themes/fonts/pack.ttf");
    const auto overrides = json::parse(R"({"fonts":{"symbols":{"path":"override.ttf"}},
        "icons":{"star":{"glyph":"U+F004","color":"#123456"}}})");
    REQUIRE(overrides);
    loader.service.submit("dark", dir.path(), "icon_themes/custom.json", 15, *overrides);
    ready = loader.wait();
    REQUIRE(ready);
    REQUIRE(ready->icons);
    const auto& star = ready->icons->icons.at("star");
    REQUIRE(star.raster);
    CHECK(star.raster->glyph == 0xF004);
    CHECK(star.rgb == 0x123456);
}
TEST_CASE("theme loader: absent glyphs keep the explicit fallback and deduplicate warnings") {
    const test::TempDir dir;
    symbol_font(dir.path() / "font.ttf");
    const auto overrides = json::parse(R"({"fonts":{"x":{"path":"font.ttf"}},
        "icons":{"a":{"font":"x","glyph":"U+10FFFF","fallback":"source"},
                 "b":{"font":"x","glyph":"U+10FFFF"}}})");
    REQUIRE(overrides);
    Loader loader;
    loader.service.submit("light", dir.path(), "builtin", 15, *overrides);
    const auto ready = loader.wait();
    REQUIRE(ready);
    REQUIRE(ready->icons);
    CHECK_FALSE(ready->icons->icons.at("a").raster);
    CHECK(ready->icons->icons.at("a").symbol == BuiltinIcon::Source);
    REQUIRE(ready->icons->warnings.size() == 1);
    CHECK(ready->icons->warnings[0].find("U+10FFFF") != std::string::npos);
}
TEST_CASE("theme loader: broken, missing and oversized fonts reject the candidate atomically") {
    const test::TempDir dir;
    Loader loader;
    for (const auto filename : {"missing.ttf", "bad.ttf", "huge.ttf"}) {
        if (std::string_view(filename) == "bad.ttf") std::ofstream(dir.path() / filename) << "not a font";
        if (std::string_view(filename) == "huge.ttf") {
            std::ofstream file(dir.path() / filename, std::ios::binary);
            file.seekp(8 * 1024 * 1024);
            file.put('x');
        }
        const auto overrides = json::parse(std::string(R"({"fonts":{"x":{"path":")") + filename +
            R"("}},"icons":{"x":{"font":"x","glyph":"U+F005"}}})");
        REQUIRE(overrides);
        loader.service.submit("light", dir.path(), "builtin", 15, *overrides);
        const auto ready = loader.wait();
        REQUIRE(ready);
        REQUIRE(ready->theme);
        CHECK_FALSE(ready->icons);
    }
    // None остаётся доступным даже при ошибочном пользовательском наборе.
    json::Object invalid;
    invalid.set("unknown", true);
    loader.service.submit("light", dir.path(), "none", 15, invalid);
    const auto disabled = loader.wait();
    REQUIRE(disabled);
    REQUIRE(disabled->icons);
    CHECK_FALSE(disabled->icons->enabled);
}
TEST_CASE("theme loader: invalid font face and rapid size changes are handled") {
    const test::TempDir dir;
    symbol_font(dir.path() / "font.ttf");
    const auto bad = json::parse(R"({"fonts":{"x":{"path":"font.ttf","face_index":255}},
        "icons":{"x":{"font":"x","glyph":"U+F005"}}})");
    REQUIRE(bad);
    Loader loader;
    loader.service.submit("dark", dir.path(), "builtin", 15, *bad);
    auto ready = loader.wait();
    REQUIRE(ready);
    CHECK_FALSE(ready->icons);
    const auto good = json::parse(R"({"fonts":{"x":{"path":"font.ttf"}},
        "icons":{"x":{"font":"x","glyph":"U+F005"}}})");
    REQUIRE(good);
    for (int i = 0; i < 20; ++i) loader.service.submit("dark", dir.path(), "builtin", 12, *good);
    const auto sequence = loader.service.submit("light", dir.path(), "builtin", 24, *good);
    ready = loader.wait();
    REQUIRE(ready);
    CHECK(ready->sequence == sequence);
    REQUIRE(ready->icons);
    REQUIRE(ready->icons->icons.at("x").raster);
    CHECK(ready->icons->icons.at("x").raster->size_px == 24);
}

namespace {
std::shared_ptr<const plugins::Catalog> asset_catalog(const std::filesystem::path& directory,
                                                     std::string_view icons = R"({"extensions":{"cpp":"document"}})") {
    const auto root = directory / "assets";
    std::filesystem::create_directories(root);
    std::ofstream(root / "plugin.json") << R"({"api_version":1,"id":"assets","name":"Assets",
        "contributes":{"color_themes":[{"id":"ocean","name":"Ocean","path":"ocean.json"}],
        "icon_themes":[{"id":"icons","name":"Icons","path":"icons.json"}]}})";
    std::ofstream(root / "ocean.json") << R"({"base":"light","colors":{"background":"#123456"}})";
    std::ofstream(root / "icons.json") << icons;
    return std::make_shared<const plugins::Catalog>(plugins::discover(directory, {}));
}
}
TEST_CASE("theme loader: plugin resources use stable ids and captured JSON") {
    const test::TempDir dir;
    const auto catalog = asset_catalog(dir.path());
    std::ofstream(dir.path() / "assets/ocean.json") << R"({"base":"dark"})";
    Loader loader;
    loader.service.submit("plugin:assets/ocean", {}, "plugin:assets/icons", 15, json::Object{}, catalog);
    const auto ready = loader.wait(); REQUIRE(ready); REQUIRE(ready->theme); REQUIRE(ready->icons);
    CHECK(ready->uses_plugins); CHECK(ready->plugins == catalog);
    CHECK(ready->theme->colors.background.r == doctest::Approx(18.0 / 255));
    CHECK(ready->icons->icon_for("test.cpp", false, false)->symbol == BuiltinIcon::Document);
    REQUIRE(ready->choices.size() == builtin_color_theme_ids().size() + 1); CHECK(ready->choices.back().id == "plugin:assets/ocean");
    CHECK(ready->choices.back().label == "Assets: Ocean");
    CHECK(color_theme_path("plugin:assets/ocean", {}, catalog.get()) == dir.path() / "assets/ocean.json");
    CHECK_FALSE(color_theme_path("plugin:assets/icons", {}, catalog.get()));
    CHECK_FALSE(icon_theme_path("plugin:assets/icons", {}));
}
TEST_CASE("theme loader: removing an owner falls back even when overrides refer to its icons") {
    const test::TempDir dir;
    const auto catalog = asset_catalog(dir.path());
    Loader loader;
    loader.service.submit("plugin:assets/ocean", {}, "plugin:assets/icons", 15, json::Object{}, catalog);
    REQUIRE(loader.wait());
    const auto empty = std::make_shared<const plugins::Catalog>(plugins::discover(dir.path(), {"assets"}));
    const auto overrides = json::parse(R"({"extensions":{"cpp":"removed-icon"}})"); REQUIRE(overrides);
    loader.service.submit("plugin:assets/ocean", {}, "plugin:assets/icons", 15, *overrides, empty);
    const auto ready = loader.wait(); REQUIRE(ready); REQUIRE(ready->theme); REQUIRE(ready->icons);
    CHECK(ready->theme->colors.background.r == builtin_color_theme("dark").colors.background.r);
    CHECK(ready->choices.size() == builtin_color_theme_ids().size()); CHECK(ready->icon_choices.size() == 2);
    CHECK(ready->warnings.size() == 1); CHECK(ready->icons->warnings.size() == 1);
    CHECK(ready->icons->icon_for("test.cpp", false, false)->symbol == BuiltinIcon::Source);
}
TEST_CASE("theme loader: plugin fonts stay inside their package while user overrides retain their origin") {
    const test::TempDir dir;
    symbol_font(dir.path() / "assets/fonts/symbols.ttf");
    const auto catalog = asset_catalog(dir.path(), R"({"fonts":{"symbols":{"path":"fonts/symbols.ttf"}},
        "icons":{"star":{"font":"symbols","glyph":"U+F005"}},"extensions":{"cpp":"star"}})");
    Loader loader;
    loader.service.submit("dark", dir.path(), "plugin:assets/icons", 15, json::Object{}, catalog);
    auto ready = loader.wait(); REQUIRE(ready); REQUIRE(ready->icons);
    REQUIRE(ready->icons->icons.at("star").raster);
    const auto first = ready->icons->icons.at("star").raster;
    symbol_font(dir.path() / "outside.ttf");
    const auto escaped = asset_catalog(dir.path(), R"({"fonts":{"symbols":{"path":"../outside.ttf"}},
        "icons":{"star":{"font":"symbols","glyph":"U+F005"}},"extensions":{"cpp":"star"}})");
    loader.service.submit("dark", dir.path(), "plugin:assets/icons", 15, json::Object{}, escaped);
    ready = loader.wait(); REQUIRE(ready); CHECK_FALSE(ready->icons); CHECK(first->bitmap.width > 0);
    const auto overrides = json::parse(R"({"fonts":{"symbols":{"path":"outside.ttf"}}})"); REQUIRE(overrides);
    loader.service.submit("dark", dir.path(), "plugin:assets/icons", 30, *overrides, escaped);
    ready = loader.wait(); REQUIRE(ready); REQUIRE(ready->icons);
    REQUIRE(ready->icons->icons.at("star").raster);
    CHECK(ready->icons->icons.at("star").raster->size_px == 30);
    std::error_code error;
    std::filesystem::create_symlink(dir.path() / "outside.ttf", dir.path() / "assets/escape.ttf", error);
    if (!error) {
        const auto linked = asset_catalog(dir.path(), R"({"fonts":{"symbols":{"path":"escape.ttf"}},
            "icons":{"star":{"font":"symbols","glyph":"U+F005"}}})");
        loader.service.submit("dark", dir.path(), "plugin:assets/icons", 15, json::Object{}, linked);
        ready = loader.wait(); REQUIRE(ready); CHECK_FALSE(ready->icons);
    }
}
TEST_CASE("theme loader: newest plugin catalog wins and invalid color data does not block icons") {
    const test::TempDir dir;
    const auto catalog = asset_catalog(dir.path());
    Loader loader;
    for (int i = 0; i < 20; ++i) loader.service.submit("plugin:assets/ocean", {}, "plugin:assets/icons", 15, json::Object{}, catalog);
    const auto empty = std::make_shared<const plugins::Catalog>();
    const auto sequence = loader.service.submit("plugin:assets/ocean", {}, "none", 15, json::Object{}, empty);
    auto ready = loader.wait(); REQUIRE(ready); CHECK(ready->sequence == sequence); REQUIRE(ready->icons);
    CHECK_FALSE(ready->icons->enabled); CHECK(ready->choices.size() == builtin_color_theme_ids().size());
    std::ofstream(dir.path() / "assets/ocean.json") << R"({"colors":{"background":"wrong"}})";
    const auto broken = std::make_shared<const plugins::Catalog>(plugins::discover(dir.path(), {}));
    loader.service.submit("plugin:assets/ocean", {}, "plugin:assets/icons", 15, json::Object{}, broken);
    ready = loader.wait(); REQUIRE(ready); CHECK_FALSE(ready->theme); REQUIRE(ready->icons);
    CHECK(ready->icons->icon_for("a.cpp", false, false)->symbol == BuiltinIcon::Document);
}
