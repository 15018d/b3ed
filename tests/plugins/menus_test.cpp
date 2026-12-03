// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>

#include "plugins/builtin.hpp"
#include "plugins/manifest.hpp"
using namespace b3ed;
using namespace b3ed::plugins;
namespace {
Result<Manifest> menu_manifest(std::string_view menus) {
    return parse_manifest(
        std::string(R"({"api_version":1,"id":"menu","name":"Menu","entry":"main.lua",
        "requires_features":["ui.menus"],"commands":[{"name":"inspect","title":"Inspect"}],"contributes":{"menus":)") +
        std::string(menus) + "}}");
}
}  // namespace
TEST_CASE("plugin menus: declared commands, filters, args and document targets") {
    const auto manifest = menu_manifest(R"([
        {"menu":"context.sidebar","command":"inspect","caption":"Preview","args":{"mode":"preview"},
         "when":{"kind":"file","extensions":["md","markdown"]},"open_document":true},
        {"menu":"context.sidebar","command":"inspect","when":{"kind":"directory"}},
        {"menu":"tools","command":"inspect"}
    ])");
    REQUIRE(manifest);
    REQUIRE(manifest->menus.size() == 3);
    const auto& file = manifest->menus[0];
    CHECK(file.open_document);
    CHECK(file.caption == "Preview");
    REQUIRE(file.args.find("mode"));
    REQUIRE(file.args.find("mode")->as_string());
    CHECK(*file.args.find("mode")->as_string() == "preview");
    CHECK(matches_menu(file, "context.sidebar", "/project/Notes.MD", false));
    CHECK(matches_menu(file, "context.sidebar", "C:\\project\\notes.markdown", false));
    CHECK_FALSE(matches_menu(file, "context.sidebar", "/project/file.cpp", false));
    CHECK_FALSE(matches_menu(file, "context.sidebar", "/project/folder.md/file", false));
    CHECK_FALSE(matches_menu(file, "context.sidebar", "/project/folder.md", true));
    CHECK_FALSE(matches_menu(file, "context.sidebar", "", false));
    CHECK_FALSE(matches_menu(file, "tools", "/project/file.md", false));
    CHECK(matches_menu(manifest->menus[1], "context.sidebar", "/project", true));
    CHECK_FALSE(matches_menu(manifest->menus[1], "context.sidebar", "/project/file.md", false));
    CHECK(matches_menu(manifest->menus[2], "tools", "", false));
}
TEST_CASE("plugin menus: malformed contributions are rejected atomically") {
    for (
        const auto* bad :
        {R"({})", R"([null])", R"([{"menu":"context.sidebar","command":"unknown"}])",
         R"([{"menu":"context.unknown","command":"inspect"}])",
         R"([{"menu":"tools","command":"inspect","typo":true}])",
         R"([{"menu":"tools","command":"inspect","caption":""}])",
         R"([{"menu":"tools","command":"inspect","caption":"a\nb"}])",
         R"([{"menu":"tools","command":"inspect","args":[]}])",
         R"([{"menu":"tools","command":"inspect","open_document":true}])",
         R"([{"menu":"context.sidebar","command":"inspect","open_document":1}])",
         R"([{"menu":"context.sidebar","command":"inspect","when":[]}])",
         R"([{"menu":"context.sidebar","command":"inspect","when":{"kind":"link"}}])",
         R"([{"menu":"context.sidebar","command":"inspect","when":{"typo":true}}])",
         R"([{"menu":"context.sidebar","command":"inspect","when":{"extensions":[".md"]}}])",
         R"([{"menu":"context.sidebar","command":"inspect","when":{"extensions":["MD"]}}])",
         R"([{"menu":"context.sidebar","command":"inspect","when":{"extensions":["md","md"]}}])",
         R"([{"menu":"context.sidebar","command":"inspect","when":{"kind":"directory"},"open_document":true}])",
         R"([{"menu":"context.sidebar","command":"inspect","when":{"kind":"directory","extensions":["md"]}}])"})
        CHECK_FALSE_MESSAGE(menu_manifest(bad), bad);
    std::string too_many = "[";
    for (int i = 0; i < 33; ++i) {
        if (i) too_many += ',';
        too_many += R"({"menu":"tools","command":"inspect"})";
    }
    too_many += ']';
    CHECK_FALSE(menu_manifest(too_many));
}
TEST_CASE("plugin menus: empty extension filters match nothing and Markdown owns its menu") {
    const auto empty = menu_manifest(
        R"([{"menu":"context.sidebar","command":"inspect","when":{"extensions":[]}}])");
    REQUIRE(empty);
    CHECK_FALSE(matches_menu(empty->menus.front(), "context.sidebar", "notes.md", false));
    const auto markdown = builtin_manifest("markdown");
    REQUIRE(markdown);
    REQUIRE(markdown->menus.size() == 1);
    const auto& item = markdown->menus.front();
    CHECK(item.command == "preview");
    CHECK(item.open_document);
    for (const auto* path : {"notes.md", "NOTES.MARKDOWN", "notes.mdown"})
        CHECK(matches_menu(item, "context.sidebar", path, false));
    CHECK_FALSE(matches_menu(item, "context.sidebar", "source.cpp", false));
    CHECK_FALSE(matches_menu(item, "context.sidebar", "folder.md", true));
    const auto disabled = discover({}, {"markdown"}, true);
    CHECK(disabled.plugins.empty());
}
