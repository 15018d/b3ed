// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "terminal/model.hpp"

#include <doctest/doctest.h>
using namespace b3ed::terminal;
namespace {
std::string text(const std::shared_ptr<const Frame>& frame) {
    if (frame->lines.empty()) return {};
    return selected_text(*frame, {frame->first_line, 0},
                         {frame->first_line + frame->lines.size() - 1, frame->columns});
}
}  // namespace
TEST_CASE("terminal model: CR, erase, cursor movement and immutable snapshots") {
    Model model(3, 20);
    model.feed("hello\rWORLD\x1b[2;1Hnext");
    const auto old = model.frame();
    CHECK(text(old).starts_with("WORLD\nnext"));
    CHECK(old->cursor_row == 1);
    CHECK(old->cursor_column == 4);
    model.feed("\r\x1b[2Kdone");
    const auto fresh = model.frame();
    CHECK(text(fresh).starts_with("WORLD\ndone"));
    CHECK(text(old).starts_with("WORLD\nnext"));
    CHECK(fresh->revision > old->revision);
}
TEST_CASE("terminal model: UTF-8 is streamed across every byte boundary") {
    const std::string input = "é😀界é";
    Model model(3, 20);
    for (const char byte : input) model.feed(std::string_view(&byte, 1));
    const auto frame = model.frame();
    CHECK(text(frame).starts_with(input));
    CHECK(frame->cursor_column == 6);
    CHECK((*frame->lines[0])[1].width == 2);
    CHECK((*frame->lines[0])[2].width == 0);
}
TEST_CASE("terminal model: truecolor, 256 colors and text attributes") {
    Model model(2, 20);
    model.feed("\x1b[1;4;38;2;12;34;56;48;5;196mX\x1b[0mY");
    const auto frame = model.frame();
    const Cell& x = (*frame->lines[0])[0];
    CHECK(x.foreground == 0x0C2238);
    CHECK(x.background == 0xFF0000);
    CHECK((x.attributes & 3U) == 3);
    CHECK((*frame->lines[0])[1].foreground == 0xBCBEC4);
}
TEST_CASE("terminal model: alternate screen preserves main screen and scrollback") {
    Model model(2, 20);
    model.feed("first\r\nsecond\r\nthird");
    const auto before = model.frame();
    REQUIRE(before->screen_start() > 0);
    model.feed("\x1b[?1049hALT");
    const auto alternate = model.frame();
    CHECK(alternate->alternate);
    CHECK(alternate->screen_start() == 0);
    CHECK(text(alternate).find("ALT") != std::string::npos);
    model.feed("\x1b[?1049l");
    const auto after = model.frame();
    CHECK_FALSE(after->alternate);
    CHECK(text(after) == text(before));
}
TEST_CASE("terminal model: scrollback is bounded and clear removes only history") {
    Model model(2, 10, 3);
    for (int i = 0; i < 20; ++i) model.feed("line\r\n");
    auto frame = model.frame();
    CHECK(frame->lines.size() == 5);
    CHECK(frame->first_line > 0);
    model.clear_history();
    frame = model.frame();
    CHECK(frame->lines.size() == 2);
    CHECK(text(frame).starts_with("line"));
}
TEST_CASE("terminal model: normal and application arrows, control and meta keys") {
    Model model;
    model.key({Key::Up, 0, 0});
    CHECK(model.take_output() == "\x1b[A");
    model.feed("\x1b[?1h");
    model.key({Key::Up, 0, 0});
    CHECK(model.take_output() == "\x1bOA");
    model.key({Key::Char, U'c', 4});
    CHECK(model.take_output() == std::string(1, '\3'));
    model.key({Key::Char, U'z', 4});
    CHECK(model.take_output() == std::string(1, '\032'));
    model.key({Key::Char, U'a', 2});
    CHECK(model.take_output() ==
          "\x1b"
          "a");
    model.key({Key::Tab, 0, 1});
    CHECK(model.take_output() == "\x1b[Z");
    model.key({Key::F5, 0, 0});
    CHECK(model.take_output() == "\x1b[15~");
}
TEST_CASE("terminal model: bracketed paste sanitizes embedded controls and terminators") {
    Model model;
    model.feed("\x1b[?2004h");
    model.paste("a\r\nb\x1b[201~c\3");
    CHECK(model.take_output() == "\x1b[200~a\rb[201~c\x1b[201~");
    model.feed("\x1b[?2004l");
    model.paste("é😀\n");
    CHECK(model.take_output() == "é😀\r");
    model.feed("\x1b[?2004h");
    model.paste(std::string(std::size_t{4} << 20U, 'a'));
    const auto large = model.take_output();
    CHECK(large.starts_with("\x1b[200~"));
    CHECK(large.ends_with("\x1b[201~"));
}
TEST_CASE("terminal model: cursor reports, titles and ignored OSC clipboard requests") {
    Model model(3, 20);
    model.feed("\x1b[2;4H\x1b[6n");
    CHECK(model.take_output() == "\x1b[2;4R");
    model.feed("\x1b]2;safe title\x07");
    CHECK(model.frame()->title == "safe title");
    model.feed("\x1b]52;c;SGVsbG8=\x07");
    CHECK(model.take_output().empty());
    model.feed(std::string("\x1b]2;") + std::string(100000, 'x') + "\x07");
    CHECK(model.frame()->title.size() <= 512);
}
TEST_CASE("terminal model: resize remains bounded and cursor can be hidden") {
    Model model(3, 20);
    model.feed("hello\x1b[?25l");
    CHECK_FALSE(model.frame()->cursor_visible);
    model.resize(5, 10);
    auto frame = model.frame();
    CHECK(frame->rows == 5);
    CHECK(frame->columns == 10);
    CHECK(text(frame).find("hello") != std::string::npos);
    model.feed("\x1b[?25h");
    CHECK(model.frame()->cursor_visible);
    model.resize(0, 0);
    CHECK(model.frame()->rows == 1);
    CHECK(model.frame()->columns == 1);
}
TEST_CASE("terminal model: selection copies wide and combining cells once") {
    Model model(3, 20);
    model.feed("é😀é\r\nnext");
    const auto frame = model.frame();
    CHECK(selected_text(*frame, {0, 0}, {0, 4}) == "é😀é");
    CHECK(selected_text(*frame, {1, 4}, {0, 0}) == "é😀é\nnext");
    CHECK(selected_text(*frame, {0, 0}, {0, 0}).empty());
}

TEST_CASE("terminal model: excessive CSI and OSC arguments remain bounded across chunks") {
    Model model(3, 20);
    model.feed("X\x1b[2;3H");
    for (int i = 0; i < 100; ++i) model.feed("\x1b[" + std::string(100, '9') + "C");
    model.feed("\x1b[" + std::string(100, ';') + "mOK");
    model.feed("\x1b[1:2:3:4:5:6:7:8:9:10:11:12:13:14:15:16:17:18:19:20m");
    model.feed("\x1b]" + std::string(1000, '9') + ";ignored\x07");
    model.feed("\x1b[0m\x1b[1;1HSAFE");
    CHECK(text(model.frame()).starts_with("SAFE"));
}
TEST_CASE("terminal model: scrolling invalidates cached screen rows") {
    Model model(2, 20);
    model.feed("one\r\ntwo");
    (void)model.frame();
    model.feed("\r\nthree");
    const auto frame = model.frame();
    CHECK(cell_text((*frame->lines[frame->screen_start()])[0]) == "t");
    CHECK(text(frame).starts_with("one\ntwo\nthree"));
}

TEST_CASE("terminal model: growing restores scrollback without losing text") {
    Model model(2, 20);
    model.feed("one\r\ntwo\r\nthree");
    const auto before = text(model.frame());
    model.resize(4, 20);
    CHECK(text(model.frame()).starts_with(before));
}

TEST_CASE("terminal model: theme changes recolor defaults and ANSI while preserving explicit RGB") {
    Model model(2, 20);
    model.feed("A\x1b[31mB\x1b[38;2;188;190;196mC\x1b[0m\r\nsecond\r\nthird");
    const auto old = model.frame();
    REQUIRE(old->lines.size() == 3);
    const auto& row = *old->lines[0];
    REQUIRE(row[0].foreground_default == 1);
    REQUIRE(row[1].foreground_index == 1);
    REQUIRE(row[2].foreground_default == 0);
    Palette palette;
    palette.foreground = 0x123456;
    palette.background = 0xFFFFFF;
    palette.ansi[1] = 0xAABBCC;
    model.set_palette(palette);
    CHECK(cell_foreground(row[0], palette) == 0x123456);
    CHECK(cell_background(row[0], palette) == 0xFFFFFF);
    CHECK(cell_foreground(row[1], palette) == 0xAABBCC);
    CHECK(cell_foreground(row[2], palette) == 0xBCBEC4);
    model.resize(3, 20);  // История возвращается на экран с исходными типами цветов.
    const auto fresh = model.frame();
    CHECK(cell_foreground((*fresh->lines[0])[0], palette) == 0x123456);
    CHECK(cell_foreground((*fresh->lines[0])[1], palette) == 0xAABBCC);
    CHECK(cell_foreground((*fresh->lines[0])[2], palette) == 0xBCBEC4);
    CHECK(row[0].foreground == 0xBCBEC4);
}
TEST_CASE("terminal model: new output resolves the updated default and ANSI colors") {
    Model model;
    Palette palette;
    palette.foreground = 0x123456;
    palette.ansi[1] = 0xFEDCBA;
    model.set_palette(palette);
    model.feed("\x1b[0mA\x1b[31mB\x1b[39mC");
    const auto frame = model.frame();
    CHECK((*frame->lines[0])[0].foreground == 0x123456);
    CHECK((*frame->lines[0])[1].foreground == 0xFEDCBA);
    CHECK((*frame->lines[0])[2].foreground == 0x123456);
}
