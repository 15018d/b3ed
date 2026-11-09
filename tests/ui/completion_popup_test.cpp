// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/completion_popup.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "render/text/font_set.hpp"

using namespace b3ed;

TEST_CASE("completion popup: navigation, narrow windows and mouse selection") {
    auto fonts = render::FontSet::load("monospace", 16.0F);
    if (!fonts) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    ui::FontMeasurer measurer(*fonts);
    ui::CompletionPopup popup(measurer);
    std::vector<ui::CompletionRow> rows;
    for (int i = 0; i < 25; ++i)
        rows.push_back({.kind = "fn", .label = "function_" + std::to_string(i), .detail = "int"});
    popup.set_rows(std::move(rows));
    popup.move_selection(-1);
    CHECK(popup.selected() == 24);
    popup.move_selection(1);
    CHECK(popup.selected() == 0);
    popup.move_page(1);
    CHECK(popup.selected() == 9);
    popup.move_page(-1);
    CHECK(popup.selected() == 0);

    // Окно уже минимальной желаемой ширины списка: std::clamp должен иметь верные границы.
    const render::Rect window{10, 20, 80, 600};
    popup.place({80, 30, 1, 20}, window);
    CHECK(popup.bounds().x >= window.x);
    CHECK(popup.bounds().right() <= window.right());
    popup.move_selection(1);
    std::size_t clicked = 99;
    popup.on_click = [&](std::size_t row) { clicked = row; };
    platform::MouseButtonEvent e{.x = popup.bounds().x + 2,
                                 .y = popup.bounds().y + 2,
                                 .button = platform::MouseButton::Right,
                                 .clicks = 1,
                                 .mods = platform::kModNone,
                                 .down = true};
    CHECK(popup.on_mouse_down(e));
    CHECK(clicked == 99);
    e.button = platform::MouseButton::Left;
    CHECK(popup.on_mouse_down(e));
    CHECK(clicked == 0);
    CHECK(popup.selected() == 0);

    popup.set_rows({});
    popup.move_selection(-1);
    popup.move_page(1);
    CHECK(popup.selected() == 0);
}
