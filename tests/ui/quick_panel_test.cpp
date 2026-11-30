// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>
#include "ui/quick_panel.hpp"

using namespace b3ed::ui;

TEST_CASE("dropdown: chooses available side and limits rows without leaving the dialog") {
    const b3ed::render::Rect viewport{20, 30, 500, 600};
    const auto below = dropdown_placement({400, 60, 100, 30}, viewport, 25, 40, 3, 200);
    CHECK(below.bounds.y == 90);
    CHECK(below.bounds.x == 320);
    CHECK(below.rows == 3);
    CHECK(below.bounds.h == 115);
    const auto above = dropdown_placement({400, 550, 100, 30}, viewport, 25, 40, 100, 200);
    CHECK(above.bounds.bottom() == 550);
    CHECK(above.rows == 12);
    for (const float width : {0.0F, 20.0F, 300.0F})
        for (const float height : {0.0F, 20.0F, 100.0F, 600.0F})
            for (const float anchor_y : {-10.0F, 30.0F, 550.0F}) {
                const b3ed::render::Rect small{20, 30, width, height};
                const auto placed =
                    dropdown_placement({400, anchor_y, 100, 30}, small, 25, 40, 100, 200);
                CAPTURE(width);
                CAPTURE(height);
                CAPTURE(anchor_y);
                CHECK(placed.bounds.x >= small.x);
                CHECK(placed.bounds.y >= small.y);
                CHECK(placed.bounds.right() <= small.right());
                CHECK(placed.bounds.bottom() <= small.bottom());
                CHECK(placed.rows >= 1);
                CHECK(placed.rows <= 12);
            }
}

TEST_CASE("bounded quick filter: small queries retain fuzzy ranking and Unicode matches") {
    std::vector<QuickItem> items{{.id = "one", .label = "Отчёт"}, {.id = "two", .label = "Other"},
                                 {.id = "three", .label = "Отчёт проекта"}};
    auto expected = items;
    fuzzy_filter(expected, "ОТ");
    bounded_fuzzy_filter(items, "ОТ");
    REQUIRE(items.size() == 2);
    REQUIRE(items.size() == expected.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        CHECK(items[i].id == expected[i].id);
        CHECK(items[i].match.positions == expected[i].match.positions);
    }
}

TEST_CASE("bounded quick filter: expensive queries use ordered Unicode subsequences") {
    const std::string prefix(1024, 'x');
    std::vector<QuickItem> items;
    for (int i = 0; i < 512; ++i)
        items.push_back({.id = std::to_string(i), .label = prefix + (i % 2 == 0 ? "О-т-ч-ё-т" : "Other")});
    // Предыдущая подсветка не должна пережить переключение на линейный поиск.
    for (auto& item : items) item.match.positions = {0};
    bounded_fuzzy_filter(items, "ОТЧЁТ");
    REQUIRE(items.size() == 256);
    for (std::size_t i = 0; i < items.size(); ++i) {
        CHECK(items[i].id == std::to_string(i * 2));
        CHECK(items[i].match.positions.empty());
    }
}

TEST_CASE("bounded quick filter: invalid or oversized queries reject matches and empty queries reset highlights") {
    for (const auto& query : {std::string(513, 'x'), std::string("\xFF")}) {
        std::vector<QuickItem> items{{.id = "one", .label = "Report"}};
        bounded_fuzzy_filter(items, query);
        CHECK(items.empty());
    }
    std::vector<QuickItem> items{{.id = "one", .label = "Report"}, {.id = "two", .label = "Other"}};
    for (auto& item : items) item.match.positions = {0};
    bounded_fuzzy_filter(items, "");
    REQUIRE(items.size() == 2);
    CHECK(items[0].id == "one");
    CHECK(items[1].id == "two");
    for (const auto& item : items) CHECK(item.match.positions.empty());
}
