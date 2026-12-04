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
#if B3ED_WITH_TOOLS
    REQUIRE(settings.set(config::Layer::kUser, "menu_git", true));
    REQUIRE(settings.set(config::Layer::kUser, "menu_project", true));
#endif
    REQUIRE(settings.set(config::Layer::kUser, "menu_layout", true));
    REQUIRE(load_menu_json(R"([{"id":"custom","caption":"Custom","children":[{"command":"editor.undo"}]}])",
                           "user", &reg, nullptr, menus, diags));
    visible = menu_bar_indices(menus, settings);
    ids.clear();
    for (const auto i : visible) ids.push_back(menus[i].id);
#if B3ED_WITH_TOOLS
    CHECK(std::ranges::find(ids, "git") != ids.end());
    CHECK(std::ranges::find(ids, "project") != ids.end());
#endif
    CHECK(std::ranges::find(ids, "layout") != ids.end());
    CHECK(ids.back() == "custom");
    const auto selection = std::ranges::find(menus, "selection", &MenuItem::id);
    REQUIRE(selection != menus.end());
    CHECK_FALSE(selection->children.empty());
    CHECK(reg.find(selection->children.front().command));
}

TEST_CASE("menu: default visible menus cover text editing without project or language tools") {
    const commands::CommandRegistry reg = registry();
    const config::Settings settings(config::builtin_schema());
    std::vector<MenuItem> menus;
    std::vector<std::string> diags;
    REQUIRE(load_menu_json(default_menu_text(), "default", &reg, nullptr, menus, diags));
    std::vector<std::string> commands;
    for (const auto i : menu_bar_indices(menus, settings)) {
        for (const auto& item : menus[i].children) {
            if (!item.separator) commands.push_back(item.command);
        }
    }
    for (const auto* command : {"app.open_file", "app.save", "app.close_file", "app.goto_file",
                                "app.goto_line", "editor.undo", "find.show", "find.show_replace",
                                "editor.indent", "app.open_settings", "app.select_color_theme"}) {
        CAPTURE(command);
        CHECK(std::ranges::find(commands, command) != commands.end());
    }
    for (const auto* command : {"app.open_folder", "app.close_folder", "app.open_project_settings",
                                "app.toggle_sidebar", "app.reveal_in_sidebar", "app.refresh_folder",
                                "find.show_in_files", "find.show_replace_in_files", "find.next_result",
                                "find.previous_result", "app.set_syntax", "app.goto_symbol",
                                "editor.toggle_line_comment"}) {
        CAPTURE(command);
        CHECK(std::ranges::find(commands, command) == commands.end());
#if B3ED_WITH_TOOLS
        CHECK(reg.find(command));
        CHECK(std::ranges::any_of(menus, [&](const auto& menu) {
            return std::ranges::any_of(menu.children, [&](const auto& item) { return item.command == command; });
        }));
#else
        CHECK_FALSE(reg.find(command));
#endif
    }
    for (const auto& command : commands) {
        CHECK_FALSE(command.starts_with("lsp."));
        CHECK_FALSE(command.starts_with("git."));
        CHECK_FALSE(command.starts_with("terminal."));
    }
}

TEST_CASE("menu: built-in sections do not contain empty groups") {
    const commands::CommandRegistry reg = registry();
    std::vector<MenuItem> menus;
    std::vector<std::string> diags;
    REQUIRE(load_menu_json(default_menu_text(), "default", &reg, nullptr, menus, diags));
    for (const auto& menu : menus) {
        CAPTURE(menu.id);
        REQUIRE_FALSE(menu.children.empty());
        CHECK_FALSE(menu.children.front().separator);
        CHECK_FALSE(menu.children.back().separator);
        for (std::size_t i = 1; i < menu.children.size(); ++i)
            CHECK_FALSE((menu.children[i - 1].separator && menu.children[i].separator));
    }
}
