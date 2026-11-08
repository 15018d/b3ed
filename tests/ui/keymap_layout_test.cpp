// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include "core/indent.hpp"
#include "ui/editor_commands.hpp"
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

TEST_CASE("keymap: lookup and rebinding") {
    Keymap k = default_keymap();
    const platform::KeyEvent ctrl_z{Key::Char, U'z', platform::kModCtrl, true, false};
    CHECK(k.lookup(ctrl_z) == "editor.undo");
    const platform::KeyEvent ctrl_shift_z{Key::Char, U'z', platform::kModCtrl | platform::kModShift, true, false};
    CHECK(k.lookup(ctrl_shift_z) == "editor.redo");
    const platform::KeyEvent up{Key::Up, 0, platform::kModNone, true, false};
    CHECK(k.lookup(up) == "editor.cursor_up");
    const platform::KeyEvent release{Key::Up, 0, platform::kModNone, false, false};
    CHECK_FALSE(k.lookup(release));
    const platform::KeyEvent plain_z{Key::Char, U'z', platform::kModNone, true, false};
    CHECK_FALSE(k.lookup(plain_z));  // обычный ввод — не команда

    const std::size_t n = k.size();
    CHECK(k.bind("ctrl+z", "custom.thing"));  // перепривязка заменяет, а не дублирует
    CHECK(k.size() == n);
    CHECK(k.lookup(ctrl_z) == "custom.thing");

    // Все команды редактора в кеймапе по умолчанию — существующие.
    for (const char* name : {"editor.cursor_left", "editor.duplicate_line", "editor.add_cursor_below"})
        CHECK(editor_command_from_name(name).has_value());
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
