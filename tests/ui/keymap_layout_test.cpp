// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include "core/indent.hpp"
#include "ui/editor_commands.hpp"
#include "ui/app_commands.hpp"
#include "ui/contexts.hpp"
#include "ui/editor_controller.hpp"
#include "ui/keymap.hpp"
#include "ui/text_layout.hpp"

using namespace b3ed;
using namespace b3ed::ui;
using platform::Key;

TEST_CASE("commands: names roundtrip") {
    for (int i = 0; i <= static_cast<int>(EditorCommand::ScrollLineDown); ++i) {
        const auto c = static_cast<EditorCommand>(i);
        const auto name = command_name(c);
        CHECK(name.starts_with("editor."));
        CHECK(editor_command_from_name(name) == c);
    }
    CHECK_FALSE(editor_command_from_name("editor.nope"));
}

TEST_CASE("keymap: parse and format chords") {
    auto c = parse_chord("Ctrl+Shift+Z");
    REQUIRE(c);
    CHECK(c->key == Key::Char);
    CHECK(c->ch == U'z');
    CHECK(c->mods == (platform::kModCtrl | platform::kModShift));
    CHECK(format_chord(*c) == "ctrl+shift+z");

    CHECK(parse_chord("alt+up")->key == Key::Up);
    CHECK(parse_chord("f12")->key == Key::F12);
    CHECK(parse_chord("ctrl++")->ch == U'+');
    CHECK(parse_chord("ctrl+space")->ch == U' ');
    CHECK_FALSE(parse_chord("ctrl+"));
    CHECK_FALSE(parse_chord("ctrl+shift"));
    CHECK_FALSE(parse_chord("a+b"));
    CHECK_FALSE(parse_chord("f13"));
    CHECK_FALSE(parse_chord("ctrl+abc"));
    for (const char* s : {"ctrl+alt+delete", "shift+pageup", "f5", "super+l", "ctrl+space"})
        CHECK(format_chord(*parse_chord(s)) == s);
}

namespace {

platform::KeyEvent key(std::string_view chord) {
    const auto c = parse_chord(chord);
    REQUIRE(c);
    return {c->key, c->ch, c->mods, true, false};
}

// Реестр со всеми командами редактора и приложения (обработчики-заглушки).
commands::CommandRegistry full_registry() {
    commands::CommandRegistry r;
    REQUIRE(register_editor_commands(r, [] { return static_cast<EditorController*>(nullptr); }));
#define B3ED_ADD(id, name, title) REQUIRE(r.add({name, title, false}, [](const json::Object&) { return Status{}; }));
    B3ED_APP_COMMANDS(B3ED_ADD)
#undef B3ED_ADD
    return r;
}

}  // namespace

TEST_CASE("keymap: display form of shortcuts") {
    CHECK(display_keys("ctrl+shift+p") == "Ctrl+Shift+P");
    CHECK(display_keys("ctrl+k ctrl+u") == "Ctrl+K Ctrl+U");
    CHECK(display_keys("ctrl+pagedown") == "Ctrl+PgDn");
    CHECK(display_keys("alt+up") == "Alt+↑");
    CHECK(display_keys("ctrl+shift+=") == "Ctrl+Shift+=");
    CHECK(display_keys("f1") == "F1");
    CHECK(display_keys("") == "");
}

TEST_CASE("keymap: single chords, rebinding and unbinding") {
    Keymap k;
    REQUIRE(k.bind("ctrl+z", "editor.undo"));
    auto m = k.feed(key("ctrl+z"));
    REQUIRE(m.kind == Keymap::Match::Kind::kCommand);
    CHECK(m.binding->command == "editor.undo");
    CHECK(k.feed(key("z")).kind == Keymap::Match::Kind::kNone);  // обычный ввод — не команда
    const platform::KeyEvent release{platform::Key::Char, U'z', platform::kModCtrl, false, false};
    CHECK(k.feed(release).kind == Keymap::Match::Kind::kNone);

    REQUIRE(k.bind("ctrl+z", "custom.thing"));  // перепривязка заменяет, а не дублирует
    CHECK(k.size() == 1);
    CHECK(k.feed(key("ctrl+z")).binding->command == "custom.thing");
    k.bind(Binding{{*parse_chord("ctrl+z")}, "", {}});  // пустая команда — отключить
    CHECK(k.size() == 0);
}

TEST_CASE("keymap: chord sequences") {
    Keymap k;
    k.bind(Binding{{*parse_chord("ctrl+k"), *parse_chord("ctrl+u")}, "upper", {}});
    k.bind(Binding{{*parse_chord("ctrl+k"), *parse_chord("ctrl+l")}, "lower", {}});
    k.bind(Binding{{*parse_chord("ctrl+k")}, "shadowed", {}});  // перекрыт аккордами

    CHECK(k.feed(key("ctrl+k")).kind == Keymap::Match::Kind::kPrefix);
    CHECK(format_keys(k.pending()) == "ctrl+k");
    const auto shift = platform::KeyEvent{platform::Key::Unknown, 0, platform::kModShift, true, false};
    CHECK(k.feed(shift).kind == Keymap::Match::Kind::kNone);  // модификатор не сбрасывает ожидание
    CHECK_FALSE(k.pending().empty());
    auto m = k.feed(key("ctrl+l"));
    REQUIRE(m.kind == Keymap::Match::Kind::kCommand);
    CHECK(m.binding->command == "lower");
    CHECK(k.pending().empty());

    k.feed(key("ctrl+k"));
    m = k.feed(key("x"));
    CHECK(m.kind == Keymap::Match::Kind::kNone);
    CHECK(m.cancelled_sequence);  // «ctrl+k x» — не команда
    CHECK(k.pending().empty());
    CHECK(k.shortcut_for("upper") == "ctrl+k ctrl+u");
}

TEST_CASE("keymap: loading keybindings.json") {
    const commands::CommandRegistry reg = full_registry();
    Keymap k;
    k.bind("ctrl+q", "app.quit");
    std::vector<std::string> diags;
    REQUIRE(k.load_json(R"([
        // мои привязки
        { "keys": ["ctrl+k", "ctrl+t"], "command": "editor.insert", "args": {"text": "TODO: "} },
        { "keys": ["ctrl+q"], "command": "" },
        { "keys": ["ctrl+j"], "command": "editor.dupliate_line" },
        { "keys": ["ctrl+bogus"], "command": "editor.undo" },
        { "keys": [], "command": "editor.undo" },
        { "keys": ["f5"], "command": "editor.undo", "args": [1] },
        { "keys": ["f6"], "command": "editor.undo", "when": "x" },
        "not an object",
    ])", "keybindings.json", &reg, diags));
    CHECK(k.feed(key("ctrl+q")).kind == Keymap::Match::Kind::kNone);  // отключена
    k.feed(key("ctrl+k"));
    const auto m = k.feed(key("ctrl+t"));
    REQUIRE(m.kind == Keymap::Match::Kind::kCommand);
    CHECK(*m.binding->args.find("text")->as_string() == "TODO: ");
    CHECK(k.feed(key("f6")).kind == Keymap::Match::Kind::kCommand);  // неизвестное поле — предупреждение, привязка есть

    REQUIRE(diags.size() == 6);
    CHECK(diags[0] == R"(keybindings.json: binding #3: unknown command "editor.dupliate_line" (did you mean "editor.duplicate_line"?))");
    CHECK(diags[1] == R"(keybindings.json: binding #4: invalid key "ctrl+bogus")");
    CHECK(diags[2].find(R"("keys" must be a non-empty array)") != std::string::npos);
    CHECK(diags[3].find(R"("args" must be an object)") != std::string::npos);
    CHECK(diags[4].find(R"(unknown field "when")") != std::string::npos);
    CHECK(diags[5].find("expected an object") != std::string::npos);

    const std::size_t before = k.size();
    CHECK_FALSE(k.load_json("[ {", "keybindings.json", &reg, diags));  // синтаксис — кеймап не тронут
    CHECK(k.size() == before);
    CHECK_FALSE(k.load_json(R"({"keys": []})", "keybindings.json", &reg, diags));

    diags.clear();
    REQUIRE(k.load_json(R"([{"keys":["f12"],"command":"plugin.demo.hello"}])", "plugins", &reg, diags));
    CHECK(diags.empty());
    const auto deferred = k.feed(key("f12"));
    REQUIRE(deferred.binding);
    CHECK(deferred.binding->command == "plugin.demo.hello");
}

TEST_CASE("keymap: built-in default_keybindings.json is valid") {
    const commands::CommandRegistry reg = full_registry();
    std::vector<std::string> diags;
    const Keymap k = default_keymap(&reg, &diags);
    for (const auto& d : diags) FAIL_CHECK(d);
    CHECK(k.size() > 50);
    StateContext editor_state;
    editor_state.add("terminal_has_focus", [] { return json::Value(false); });
    CHECK(k.shortcut_for("editor.undo", {}, &editor_state) == "ctrl+z");
    CHECK(k.shortcut_for("app.zoom_in") == "ctrl+shift+=");
    CHECK(default_keybindings_text().find("\"editor.add_next_occurrence\"") != std::string_view::npos);
}

// Состояния приложения (как в EditorApp): оверлей, боковая панель.
struct AppState {
    std::string overlay;  // "" — оверлей закрыт
    bool sidebar_focus = false;
    StateContext context;
    std::string find_field;  // "" — фокус не в панели поиска
    AppState() {
        context.add("overlay_visible", [this] { return json::Value(!overlay.empty()); });
        context.add("overlay_name", [this] { return json::Value(overlay); });
        context.add("sidebar_has_focus", [this] { return json::Value(sidebar_focus); });
        context.add("find_panel_visible", [this] { return json::Value(!find_field.empty()); });
        context.add("find_panel_has_focus", [this] { return json::Value(!find_field.empty()); });
        context.add("find_panel_field", [this] { return json::Value(find_field); });
        context.add("find_panel_mode", [] { return json::Value("find"); });
        // Остальные ключи приложения — «выключены» (тот же список, что в EditorApp).
        for (const std::string_view key : kAppStateKeys) {
            const auto known = context.keys();
            if (std::ranges::find(known, key) == known.end()) context.add(std::string(key), [] { return json::Value(false); });
        }
    }
};

TEST_CASE("keymap: default bindings use only known context keys; overlay and side bar keys win when active") {
    const commands::CommandRegistry reg = full_registry();
    AppState state;
    const EditorContext editor([] { return static_cast<const EditorController*>(nullptr); });
    ContextChain chain;
    chain.add(state.context);
    chain.add(editor);
    const LanguageContext language([] { return std::optional<LanguageContext::Info>{}; });
    chain.add(language);
    std::vector<std::string> diags;
    Keymap k = default_keymap(&reg, &diags, &chain);
    for (const auto& d : diags) FAIL_CHECK(d);
    CHECK(k.shortcut_for("app.command_palette") == "ctrl+shift+p");
    json::Object file_menu;
    file_menu.set("id", "file");
    CHECK(k.shortcut_for("app.open_menu", file_menu, &chain) == "alt+f");
    CHECK(k.shortcut_for("app.open_folder", {}, &chain) == "ctrl+k ctrl+o");

    const auto command_for = [&](std::string_view chord) {
        const auto m = k.feed(key(chord), &chain);
        REQUIRE(m.binding);
        return m.binding->command;
    };
    CHECK(command_for("down") == "editor.cursor_down");
    state.sidebar_focus = true;
    CHECK(command_for("down") == "sidebar.select_next");
    CHECK(command_for("enter") == "sidebar.open");
    CHECK(command_for("left") == "sidebar.collapse");
    state.sidebar_focus = false;
    state.overlay = "command_palette";
    CHECK(command_for("down") == "overlay.select_next");
    CHECK(command_for("enter") == "overlay.accept");
    CHECK(command_for("tab") == "overlay.complete");
    CHECK(command_for("escape") == "overlay.cancel");
    CHECK(command_for("left") == "editor.cursor_left");  // в поле ввода палитры — обычное движение
    state.overlay = "";
    state.find_field = "find";
    CHECK(command_for("enter") == "find.next");
    CHECK(command_for("tab") == "find.next_field");
    CHECK(command_for("escape") == "find.close");
    state.find_field = "replace";
    CHECK(command_for("enter") == "find.replace_next");
    state.find_field = "";
    state.overlay = "menu";
    CHECK(command_for("left") == "menu.previous");
    CHECK(command_for("right") == "menu.next");

    // Клавиши, перехваченные позже другой командой или отключённые, сочетанием команды не считаются.
    REQUIRE(k.load_json(R"([{"keys": ["ctrl+shift+p"], "command": "editor.select_all"},
                            {"keys": ["f1"], "command": ""}])", "user.json", &reg, diags, &chain));
    CHECK_FALSE(k.shortcut_for("app.command_palette"));
}

TEST_CASE("commands: registry") {
    commands::CommandRegistry r;
    int calls = 0;
    std::string seen;
    REQUIRE(r.add({"test.inc", "Increment", false}, [&](const json::Object& args) -> Status {
        calls += static_cast<int>(args.find("by") ? args.find("by")->as_integer().value_or(1) : 1);
        return {};
    }));
    REQUIRE(r.add({"test.fail", "Fail", false}, [](const json::Object&) -> Status { return Error{0, "boom"}; }));
    REQUIRE(r.add({"test.loop", "Loop", false}, [&](const json::Object&) { return r.execute("test.loop"); }));
    CHECK_FALSE(r.add({"test.inc", "Dup", false}, [](const json::Object&) { return Status{}; }));
    CHECK_FALSE(r.add({"", "Empty", false}, [](const json::Object&) { return Status{}; }));

    Connection c = r.on_executed().connect([&](std::string_view name, const json::Object&) { seen = name; });
    json::Object args;
    args.set("by", 5);
    REQUIRE(r.execute("test.inc", args));
    REQUIRE(r.execute("test.inc"));
    CHECK(calls == 6);
    CHECK(seen == "test.inc");

    const Status unknown = r.execute("test.icn");
    REQUIRE_FALSE(unknown);
    CHECK(unknown.error().message == R"(unknown command "test.icn" (did you mean "test.inc"?))");
    CHECK_FALSE(r.execute("test.fail"));
    CHECK(seen == "test.inc");  // неуспешная команда не попадает в журнал
    const Status loop = r.execute("test.loop");  // защита от бесконечной рекурсии
    REQUIRE_FALSE(loop);
    CHECK(loop.error().message.find("recursion is too deep") != std::string::npos);

    REQUIRE(r.all().size() == 3);
    CHECK(r.all()[0]->name == "test.fail");  // по имени
    CHECK(r.remove("test.fail"));
    CHECK_FALSE(r.find("test.fail"));
    REQUIRE(r.add({"test.remove", "Remove", false}, [&](const json::Object&) -> Status { r.remove("test.remove"); return {}; }));
    const auto* entry = r.find("test.remove");
    REQUIRE(entry);
    REQUIRE(r.execute(entry->name));
    CHECK(seen == "test.remove");
}

TEST_CASE("layout: carets, tabs and hit testing") {
    CellMeasurer m(10, 20, 4);
    const LineLayout& l = m.layout("a\tbЯ");
    REQUIRE(l.carets.size() == 5);  // 0, 1, 2, 3, 5
    CHECK(l.x_of(0) == 0);
    CHECK(l.x_of(1) == 10);
    CHECK(l.x_of(2) == 40);  // таб до колонки 4
    CHECK(l.x_of(3) == 50);
    CHECK(l.x_of(4) == 50);  // внутри «Я» — начало символа
    CHECK(l.x_of(5) == 60);
    CHECK(l.width == 60);
    CHECK(l.hit(-5) == 0);
    CHECK(l.hit(14) == 1);
    CHECK(l.hit(26) == 2);   // ближе к концу таба
    CHECK(l.hit(24) == 1);
    CHECK(l.hit(1000) == 5);

    CHECK(next_tab_stop(0, 10, 4) == 40);
    CHECK(next_tab_stop(30, 10, 4) == 40);
    CHECK(next_tab_stop(38, 10, 4) == 80);  // меньше полуячейки до позиции — через одну
    CHECK(m.layout("").carets.size() == 1);
}

TEST_CASE("indent: detection") {
    const IndentStyle fallback{.use_tabs = false, .width = 4};
    CHECK(detect_indentation(PieceTree("a\n  b\n    c\n  d\n"), fallback) == IndentStyle{false, 2});
    CHECK(detect_indentation(PieceTree("a\n\tb\n\t\tc\n"), fallback).use_tabs);
    CHECK(detect_indentation(PieceTree("x\n        y\n"), fallback) == IndentStyle{false, 8});
    CHECK(detect_indentation(PieceTree("no indent\nat all\n"), fallback) == fallback);
    CHECK(detect_indentation(PieceTree("f {\n    a\n\n    b\n        c\n}\n"), fallback) == IndentStyle{false, 4});

    const PieceTree t("  \tx\nnone");
    CHECK(leading_whitespace(t, 0) == TextRange{0, 3});
    CHECK(leading_whitespace(t, 1) == TextRange{5, 5});
}

TEST_CASE("keymap: terminal controls reach the shell and editor bindings return with focus") {
    const commands::CommandRegistry reg = full_registry();
    bool terminal = true;
    StateContext state;
    for (const auto name : kAppStateKeys)
        if (name != "terminal_has_focus") state.add(std::string(name), [] { return json::Value(false); });
    state.add("terminal_has_focus", [&] { return json::Value(terminal); });
    Keymap keymap = default_keymap(&reg);
    for (auto chord : {"ctrl+c", "ctrl+z", "ctrl+a", "ctrl+p", "ctrl+q", "ctrl+s", "alt+f", "tab", "up", "f1", "f12"})
        CHECK(keymap.feed(key(chord), &state).kind == Keymap::Match::Kind::kNone);
    CHECK(keymap.feed(key("ctrl+shift+c"), &state).binding->command == "terminal.copy");
    CHECK(keymap.feed(key("ctrl+shift+p"), &state).binding->command == "app.command_palette");
    terminal = false;
    CHECK(keymap.feed(key("ctrl+c"), &state).binding->command == "editor.copy");
}

TEST_CASE("keymap: settings dialog owns navigation, apply and close shortcuts") {
    const commands::CommandRegistry reg = full_registry();
    StateContext state;
    state.add("overlay_visible", [] { return json::Value(true); });
    state.add("overlay_name", [] { return json::Value("settings"); });
    state.add("terminal_has_focus", [] { return json::Value(false); });
    Keymap keymap = default_keymap(&reg);
    for (const auto& [chord, command] : std::vector<std::pair<std::string, std::string>>{
             {"tab", "settings.next"},
             {"shift+tab", "settings.previous"},
             {"ctrl+f", "settings.search"},
             {"alt+down", "settings.open_choices"},
             {"ctrl+tab", "settings.next_category"},
             {"ctrl+shift+tab", "settings.previous_category"},
             {"ctrl+s", "overlay.accept"},
             {"ctrl+w", "overlay.cancel"},
             {"enter", "overlay.accept"},
             {"escape", "overlay.cancel"}}) {
        const auto match = keymap.feed(key(chord), &state);
        REQUIRE(match.binding);
        CHECK(match.binding->command == command);
    }
}

TEST_CASE("keymap: unconditional disable removes contextual defaults and can be rebound") {
    bool terminal = false;
    StateContext state;
    state.add("terminal_has_focus", [&] { return json::Value(terminal); });
    Keymap keymap = default_keymap();
    REQUIRE(keymap.feed(key("ctrl+q"), &state).binding->command == "app.quit");
    std::vector<std::string> diagnostics;
    REQUIRE(keymap.load_json(R"([{"keys":["ctrl+q"],"command":""}])",
                            "user.json", nullptr, diagnostics));
    CHECK(diagnostics.empty());
    CHECK(keymap.feed(key("ctrl+q"), &state).kind == Keymap::Match::Kind::kNone);
    CHECK_FALSE(keymap.shortcut_for("app.quit", {}, &state));
    terminal = true;
    CHECK(keymap.feed(key("ctrl+q"), &state).kind == Keymap::Match::Kind::kNone);
    REQUIRE(keymap.bind("ctrl+q", "custom.quit"));
    CHECK(keymap.feed(key("ctrl+q"), &state).binding->command == "custom.quit");
}

TEST_CASE("keymap: Escape cancels a tab drag before other actions and returns to them afterward") {
    const commands::CommandRegistry registry = full_registry();
    bool dragging = false;
    StateContext state;
    state.add("tab_dragging", [&] { return json::Value(dragging); });
    state.add("terminal_has_focus", [] { return json::Value(false); });
    std::string expected = "editor.collapse_selections";
    SUBCASE("document selections") {}
    SUBCASE("completion popup") {
        state.add("completion_active", [] { return json::Value(true); });
        expected = "completion.close";
    }
    SUBCASE("snippet selection") {
        state.add("snippet_active", [] { return json::Value(true); });
        state.add("editor_has_focus", [] { return json::Value(true); });
        expected = "editor.snippet_cancel";
    }
    SUBCASE("overlay") {
        state.add("overlay_visible", [] { return json::Value(true); });
        expected = "overlay.cancel";
    }
    Keymap keymap = default_keymap(&registry);
    const auto before = keymap.feed(key("escape"), &state);
    REQUIRE(before.binding);
    CHECK(before.binding->command == expected);
    dragging = true;
    const auto during = keymap.feed(key("escape"), &state);
    REQUIRE(during.binding);
    CHECK(during.binding->command == "app.cancel_tab_drag");
    dragging = false;
    const auto after = keymap.feed(key("escape"), &state);
    REQUIRE(after.binding);
    CHECK(after.binding->command == expected);
}
