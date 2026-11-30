// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "config/settings.hpp"
#include "ui/app_commands.hpp"
#include "ui/contexts.hpp"
#include "ui/editor_commands.hpp"
#include "ui/menu.hpp"

using namespace b3ed;
using namespace b3ed::ui;

namespace {

commands::CommandRegistry registry() {
    commands::CommandRegistry r;
    REQUIRE(register_editor_commands(r, [] { return static_cast<EditorController*>(nullptr); }));
#define B3ED_ADD(id, name, title) REQUIRE(r.add({name, title, false}, [](const json::Object&) { return Status{}; }));
    B3ED_APP_COMMANDS(B3ED_ADD)
#undef B3ED_ADD
    return r;
}

}  // namespace

TEST_CASE("menu: built-in default_menu.json is valid") {
    const commands::CommandRegistry reg = registry();
    config::Settings settings(config::builtin_schema());
    const SettingsContext settings_ctx(settings);
    StateContext state;
    for (const std::string_view key : kAppStateKeys) state.add(std::string(key), [] { return json::Value(false); });
    const EditorContext editor([] { return static_cast<const EditorController*>(nullptr); });
    ContextChain chain;
    chain.add(settings_ctx);
    chain.add(state);
    chain.add(editor);

    std::vector<MenuItem> menus;
    std::vector<std::string> diags;
    REQUIRE(load_menu_json(default_menu_text(), "default_menu.json", &reg, &chain, menus, diags));
    for (const auto& d : diags) FAIL_CHECK(d);
    REQUIRE(menus.size() >= 5);
    CHECK(menus[0].id == "file");
    CHECK(menus[0].caption == "File");
    CHECK(menus[0].children[0].command == "app.new_file");
    CHECK(menus[0].children[0].caption.empty());  // заголовок — из реестра

    // Галочка «Auto Save» — условие на настройку.
    const auto auto_save = std::ranges::find(menus[0].children, std::string("app.toggle_auto_save"), &MenuItem::command);
    REQUIRE(auto_save != menus[0].children.end());
    CHECK(auto_save->is_checkbox);
    CHECK_FALSE(conditions_hold(auto_save->checkbox, &chain));
    REQUIRE(settings.set(config::Layer::kUser, "auto_save", "after_delay"));
    CHECK(conditions_hold(auto_save->checkbox, &chain));
}

TEST_CASE("menu: user menu.json extends menus by id, problems are reported per item") {
    const commands::CommandRegistry reg = registry();
    std::vector<MenuItem> menus;
    std::vector<std::string> diags;
    REQUIRE(load_menu_json(default_menu_text(), "default", &reg, nullptr, menus, diags));
    const std::size_t file_items = menus[0].children.size();
    const std::size_t count = menus.size();
    diags.clear();
    REQUIRE(load_menu_json(R"([
        { "id": "file", "children": [ { "caption": "-" }, { "caption": "Tab 2", "command": "app.select_file", "args": { "index": 1 } } ] },
        { "id": "tools", "caption": "Tools", "children": [
            { "command": "app.sav" },
            { "caption": 5 },
            { "command": "editor.undo", "colour": "red" },
        ] },
        { "caption": "no id" },
    ])", "menu.json", &reg, nullptr, menus, diags));
    CHECK(menus[0].children.size() == file_items + 2);
    CHECK(menus[0].children.back().args.find("index")->as_integer() == 1);
    REQUIRE(menus.size() == count + 1);
    CHECK(menus.back().caption == "Tools");
    REQUIRE(menus.back().children.size() == 1);  // только editor.undo
    REQUIRE(diags.size() == 4);
    CHECK(diags[0].find(R"(unknown command "app.sav" (did you mean "app.save"?))") != std::string::npos);
    CHECK(diags[1].find(R"("caption" must be a string)") != std::string::npos);
    CHECK(diags[2].find(R"(unknown field "colour")") != std::string::npos);
    CHECK(diags[3].find(R"("id" (string) is required)") != std::string::npos);

    CHECK_FALSE(load_menu_json("[ {", "broken.json", &reg, nullptr, menus, diags));
    CHECK(menus.size() == count + 1);  // синтаксическая ошибка — меню не тронуто

    diags.clear();
    REQUIRE(load_menu_json(R"([{"id":"plugins","caption":"Plugins","children":[{"command":"plugin.demo.hello"}]}])",
                           "plugins", &reg, nullptr, menus, diags));
    CHECK(diags.empty());
    REQUIRE(menus.back().children.size() == 1);
    CHECK(menus.back().children.front().command == "plugin.demo.hello");
}

TEST_CASE("menu: compact bar hides optional sections without removing commands or custom menus") {
    const commands::CommandRegistry reg = registry();
    config::Settings settings(config::builtin_schema());
    std::vector<MenuItem> menus;
    std::vector<std::string> diags;
    REQUIRE(load_menu_json(default_menu_text(), "default", &reg, nullptr, menus, diags));
    auto visible = menu_bar_indices(menus, settings);
    std::vector<std::string> ids;
    for (const auto i : visible) ids.push_back(menus[i].id);
    CHECK(ids == std::vector<std::string>{"file", "edit", "find", "view", "preferences", "help"});
    REQUIRE(settings.set(config::Layer::kUser, "menu_git", true));
    REQUIRE(settings.set(config::Layer::kUser, "menu_layout", true));
    REQUIRE(load_menu_json(R"([{"id":"custom","caption":"Custom","children":[{"command":"editor.undo"}]}])",
                           "user", &reg, nullptr, menus, diags));
    visible = menu_bar_indices(menus, settings);
    ids.clear();
    for (const auto i : visible) ids.push_back(menus[i].id);
    CHECK(std::ranges::find(ids, "git") != ids.end());
    CHECK(std::ranges::find(ids, "layout") != ids.end());
    CHECK(ids.back() == "custom");
    const auto selection = std::ranges::find(menus, "selection", &MenuItem::id);
    REQUIRE(selection != menus.end());
    CHECK_FALSE(selection->children.empty());
    CHECK(reg.find(selection->children.front().command));
}
