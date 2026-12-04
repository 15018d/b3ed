// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/split_layout.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "render/text/font_set.hpp"
#include "ui/tab_bar.hpp"
#if B3ED_WITH_TOOLS
#include "ui/tree_view.hpp"
#endif

using namespace b3ed;
using namespace b3ed::ui;

namespace {

std::optional<render::FontSet> system_fonts() {
    auto fonts = render::FontSet::load("monospace", 16.0F);
    if (!fonts) return std::nullopt;
    return std::move(*fonts);
}

bool near(float a, float b) { return std::abs(a - b) <= 2; }

}  // namespace

TEST_CASE("splits: grid of groups, neighbours, removal collapses nodes") {
    auto fonts = system_fonts();
    if (!fonts) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    FontMeasurer measurer(*fonts);
    SplitLayout split(measurer);
    int created = 0;
    split.on_group_created = [&](EditorGroup&) { ++created; };
    split.set_bounds({0, 0, 1000, 600});
    REQUIRE(split.groups().size() == 1);
    EditorGroup& a = *split.groups().front();
    CHECK(a.bounds().w == 1000);

    // a | b
    EditorGroup& b = split.split(a, SplitDirection::kRight);
    CHECK(created == 1);
    CHECK(split.groups() == std::vector<EditorGroup*>{&a, &b});
    CHECK(near(a.bounds().w, b.bounds().w));
    CHECK(b.bounds().x > a.bounds().right());  // между ними — граница-разделитель

    // a | (b над c)
    EditorGroup& c = split.split(b, SplitDirection::kDown);
    CHECK(split.groups() == std::vector<EditorGroup*>{&a, &b, &c});
    CHECK(near(b.bounds().x, c.bounds().x));
    CHECK(c.bounds().y > b.bounds().y);
    CHECK(near(c.bounds().h, b.bounds().h));
    CHECK(near(a.bounds().h, 600));

    // d слева от a в том же ряду: a делит своё место пополам, b/c не меняются.
    const float bw = b.bounds().w;
    EditorGroup& d = split.split(a, SplitDirection::kLeft);
    CHECK(split.groups() == std::vector<EditorGroup*>{&d, &a, &b, &c});
    CHECK(near(b.bounds().w, bw));
    CHECK(near(d.bounds().w, a.bounds().w));

    CHECK(split.neighbor(a, SplitDirection::kRight) == &b);  // b и c справа; у b — то же место сверху
    CHECK(split.neighbor(c, SplitDirection::kUp) == &b);
    CHECK(split.neighbor(c, SplitDirection::kLeft) == &a);
    CHECK(split.neighbor(a, SplitDirection::kLeft) == &d);
    CHECK(split.neighbor(d, SplitDirection::kLeft) == nullptr);
    CHECK(split.neighbor(b, SplitDirection::kUp) == nullptr);

    // Убрали c — колонка (b над c) схлопнулась в b на всю высоту.
    split.remove(c);
    CHECK(split.groups() == std::vector<EditorGroup*>{&d, &a, &b});
    CHECK(near(b.bounds().h, 600));
    split.remove(d);
    split.remove(a);
    CHECK(split.groups() == std::vector<EditorGroup*>{&b});
    CHECK(b.bounds().w == 1000);
    split.remove(b);  // последнюю — нельзя
    CHECK(split.groups().size() == 1);
}

TEST_CASE("splits: shape round trip creates and removes groups") {
    auto fonts = system_fonts();
    if (!fonts) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    FontMeasurer measurer(*fonts);
    SplitLayout split(measurer);
    split.set_bounds({0, 0, 1000, 600});
    EditorGroup& first = *split.groups().front();

    // a | (b над c), доли 0.3 / 0.7
    const SplitShape shape{.row = true,
                           .weights = {3, 7},
                           .children = {SplitShape{}, SplitShape{.row = false, .weights = {1, 1},
                                                                 .children = {SplitShape{}, SplitShape{}}}}};
    const auto groups = split.set_shape(shape);
    REQUIRE(groups.size() == 3);
    CHECK(groups.front() == &first);  // существующая группа занимает первый лист
    CHECK(near(groups[0]->bounds().w, 300));
    CHECK(near(groups[1]->bounds().h, groups[2]->bounds().h));
    CHECK(groups[2]->bounds().y > groups[1]->bounds().y);

    const SplitShape back = split.shape();
    REQUIRE(back.children.size() == 2);
    CHECK(back.row);
    CHECK(std::abs(back.weights[0] - 0.3F) < 1e-5F);
    CHECK_FALSE(back.children[1].row);
    CHECK(back.children[1].children.size() == 2);

    // Обратно к одной группе; доли не того размера — поровну.
    const auto one = split.set_shape(SplitShape{});
    CHECK(one == std::vector<EditorGroup*>{&first});
    const auto two = split.set_shape(SplitShape{.row = true, .weights = {1}, .children = {SplitShape{}, SplitShape{}}});
    REQUIRE(two.size() == 2);
    CHECK(near(two[0]->bounds().w, two[1]->bounds().w));
}

TEST_CASE("splits: drop targets for dragged tabs") {
    auto fonts = system_fonts();
    if (!fonts) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    FontMeasurer measurer(*fonts);
    SplitLayout split(measurer);
    split.set_bounds({0, 0, 1000, 600});
    EditorGroup& a = *split.groups().front();
    EditorGroup& b = split.split(a, SplitDirection::kRight);
    const render::Rect r = b.bounds();

    CHECK_FALSE(split.drop_target(-5, 10));  // мимо групп
    const auto center = split.drop_target(r.x + (r.w / 2), r.y + (r.h / 2));
    REQUIRE(center);
    CHECK(center->group == &b);
    CHECK_FALSE(center->split);
    CHECK_FALSE(center->index);  // пустая группа — без полосы вкладок

    const auto right = split.drop_target(r.right() - 5, r.y + (r.h / 2));
    REQUIRE(right);
    CHECK(right->split == SplitDirection::kRight);
    CHECK(split.drop_target(r.x + 5, r.y + (r.h / 2))->split == SplitDirection::kLeft);
    CHECK(split.drop_target(r.x + (r.w / 2), r.y + 5)->split == SplitDirection::kUp);
    CHECK(split.drop_target(r.x + (r.w / 2), r.bottom() - 5)->split == SplitDirection::kDown);
    CHECK(split.drop_target(a.bounds().x + 5, 300)->group == &a);

    // Подсветка цели не мешает убрать группу.
    split.set_drop_highlight(right);
    split.remove(b);
    split.set_drop_highlight(std::nullopt);
}

TEST_CASE("tab bar: drag beyond the threshold reports positions, a click does not") {
    auto fonts = system_fonts();
    if (!fonts) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    FontMeasurer measurer(*fonts);
    auto bar_owner = std::make_unique<TabBar>(measurer);
    TabBar& bar = *bar_owner;
    WidgetHost host(std::move(bar_owner));
    host.set_bounds({0, 0, 800, 30});
    bar.set_tabs({{.title = "a.txt"}, {.title = "b.txt"}, {.title = "c.txt"}}, 0);

    std::vector<std::size_t> selected;
    std::vector<std::pair<std::size_t, float>> drags;
    std::vector<std::pair<std::size_t, float>> drops;
    bar.on_select = [&](std::size_t i) { selected.push_back(i); };
    bar.on_drag = [&](std::size_t i, float x, float) { drags.emplace_back(i, x); };
    bar.on_drop = [&](std::size_t i, float x, float) { drops.emplace_back(i, x); };

    // Место вставки — по серединам вкладок.
    CHECK(bar.insertion_index(0) == 0);
    CHECK(bar.insertion_index(799) == 3);
    const float x1 = bar.insertion_marker(1).x;
    CHECK(bar.insertion_index(x1 + 1) == 1);

    // Щелчок с дрожанием — выбор, не перетаскивание.
    const float y = 15;
    host.mouse_button({.x = 10, .y = y, .button = platform::MouseButton::Left, .clicks = 1, .mods = 0, .down = true});
    host.mouse_move({.x = 11, .y = y, .mods = 0, .left_down = true});
    host.mouse_button({.x = 11, .y = y, .button = platform::MouseButton::Left, .clicks = 1, .mods = 0, .down = false});
    CHECK(selected == std::vector<std::size_t>{0});
    CHECK(drags.empty());
    CHECK(drops.empty());

    // Протянули первую вкладку вправо — on_drag на каждом движении, on_drop при отпускании.
    host.mouse_button({.x = 10, .y = y, .button = platform::MouseButton::Left, .clicks = 1, .mods = 0, .down = true});
    host.mouse_move({.x = 200, .y = y, .mods = 0, .left_down = true});
    CHECK(bar.dragging());
    host.mouse_move({.x = 400, .y = 300, .mods = 0, .left_down = true});  // ушли с полосы — всё ещё тянем
    host.mouse_button({.x = 400, .y = 300, .button = platform::MouseButton::Left, .clicks = 1, .mods = 0, .down = false});
    CHECK_FALSE(bar.dragging());
    REQUIRE(drags.size() == 2);
    CHECK(drags.back() == std::pair<std::size_t, float>{0, 400.0F});
    REQUIRE(drops.size() == 1);
    CHECK(drops.front().first == 0);
}

TEST_CASE("tab bar: cancellation stops the gesture until a new press") {
    auto fonts = system_fonts();
    if (!fonts) {
        MESSAGE("no monospace font installed — skipping");
        return;
    }
    FontMeasurer measurer(*fonts);
    auto owner = std::make_unique<TabBar>(measurer);
    TabBar& bar = *owner;
    WidgetHost host(std::move(owner));
    host.set_bounds({0, 0, 800, 30});
    bar.set_tabs({{.title = "a.txt"}, {.title = "b.txt"}}, 0);
    int drags = 0, drops = 0;
    bar.on_drag = [&](std::size_t, float, float) { ++drags; };
    bar.on_drop = [&](std::size_t, float, float) { ++drops; };
    CHECK_FALSE(bar.cancel_drag());
    host.mouse_button({.x = 10,
                       .y = 15,
                       .button = platform::MouseButton::Left,
                       .clicks = 1,
                       .mods = 0,
                       .down = true});
    SUBCASE("cancel a press before the drag threshold") {
        CHECK_FALSE(bar.dragging());
    }
    SUBCASE("cancel an active drag outside the tab bar") {
        host.mouse_move({.x = 400, .y = 300, .mods = 0, .left_down = true});
        REQUIRE(bar.dragging());
        CHECK(drags == 1);
    }
    const auto revision = host.revision();
    CHECK(bar.cancel_drag());
    CHECK_FALSE(bar.dragging());
    CHECK(host.revision() > revision);
    CHECK_FALSE(bar.cancel_drag());
    drags = 0;
    host.mouse_move({.x = 600, .y = 300, .mods = 0, .left_down = true});
    host.mouse_button({.x = 600,
                       .y = 300,
                       .button = platform::MouseButton::Left,
                       .clicks = 1,
                       .mods = 0,
                       .down = false});
    CHECK(drags == 0);
    CHECK(drops == 0);
    // После нового нажатия обычное перетаскивание снова работает.
    host.mouse_button({.x = 10,
                       .y = 15,
                       .button = platform::MouseButton::Left,
                       .clicks = 1,
                       .mods = 0,
                       .down = true});
    host.mouse_move({.x = 400, .y = 300, .mods = 0, .left_down = true});
    REQUIRE(bar.dragging());
    host.mouse_button({.x = 400,
                       .y = 300,
                       .button = platform::MouseButton::Left,
                       .clicks = 1,
                       .mods = 0,
                       .down = false});
    CHECK(drags == 1);
    CHECK(drops == 1);
    CHECK_FALSE(bar.dragging());
}

TEST_CASE("tab bar: cancelling the host clears the gesture without a drop") {
    auto fonts = system_fonts();
    REQUIRE(fonts);
    FontMeasurer measurer(*fonts);
    auto owner = std::make_unique<TabBar>(measurer);
    TabBar& bar = *owner;
    WidgetHost host(std::move(owner));
    host.set_bounds({0, 0, 800, 30});
    bar.set_tabs({{.title = "a.txt"}, {.title = "b.txt"}}, 0);
    int drops = 0;
    bar.on_drop = [&](std::size_t, float, float) { ++drops; };
    host.mouse_button({.x = 10,
                       .y = 15,
                       .button = platform::MouseButton::Left,
                       .clicks = 1,
                       .mods = 0,
                       .down = true});
    host.mouse_move({.x = 400, .y = 300, .mods = 0, .left_down = true});
    REQUIRE(bar.dragging());
    host.cancel_mouse();
    CHECK_FALSE(bar.dragging());
    host.mouse_move({.x = 600, .y = 300, .mods = 0, .left_down = true});
    CHECK_FALSE(host.mouse_button({.x = 600,
                                   .y = 300,
                                   .button = platform::MouseButton::Left,
                                   .clicks = 1,
                                   .mods = 0,
                                   .down = false}));
    CHECK(drops == 0);
}

#if B3ED_WITH_TOOLS
TEST_CASE("tree view: cancelling a press or drag never activates or moves a file") {
    auto fonts = system_fonts();
    REQUIRE(fonts);
    FontMeasurer measurer(*fonts);
    auto owner = std::make_unique<TreeView>(measurer);
    TreeView& tree = *owner;
    WidgetHost host(std::move(owner));
    host.set_bounds({0, 0, 300, 200});
    tree.set_rows({{.label = "file.txt"}});
    int actions = 0;
    tree.on_activate = [&](std::size_t) { ++actions; };
    tree.on_drop = [&](std::size_t, float, float) { ++actions; };
    host.mouse_button({.x = 10,
                       .y = 10,
                       .button = platform::MouseButton::Left,
                       .clicks = 1,
                       .mods = 0,
                       .down = true});
    SUBCASE("pressed file") {}
    SUBCASE("dragged file") {
        host.mouse_move({.x = 100, .y = 100, .mods = 0, .left_down = true});
        tree.set_drop_target(0);
    }
    host.cancel_mouse();
    host.mouse_move({.x = 100, .y = 100, .mods = 0, .left_down = true});
    CHECK_FALSE(host.mouse_button({.x = 100,
                                   .y = 100,
                                   .button = platform::MouseButton::Left,
                                   .clicks = 1,
                                   .mods = 0,
                                   .down = false}));
    CHECK(actions == 0);
}

#endif

TEST_CASE("splitters: cursor matches the resize direction in nested groups") {
    auto fonts = system_fonts();
    REQUIRE(fonts);
    FontMeasurer measurer(*fonts);
    auto owner = std::make_unique<SplitLayout>(measurer);
    SplitLayout& split = *owner;
    WidgetHost host(std::move(owner));
    host.set_bounds({0, 0, 1000, 600});
    EditorGroup& left = *split.groups().front();
    EditorGroup& top = split.split(left, SplitDirection::kRight);
    const float x = (left.bounds().right() + top.bounds().x) / 2;
    host.mouse_move({.x = x, .y = 100});
    CHECK(host.mouse_cursor() == platform::MouseCursor::ResizeHorizontal);
    EditorGroup& bottom = split.split(top, SplitDirection::kDown);
    CHECK(host.mouse_cursor() == platform::MouseCursor::ResizeHorizontal);
    const float y = (top.bounds().bottom() + bottom.bounds().y) / 2;
    const float right_x = top.bounds().x + top.bounds().w / 2;
    host.mouse_move({.x = right_x, .y = y});
    CHECK(host.mouse_cursor() == platform::MouseCursor::ResizeVertical);
    host.mouse_button({.x = right_x, .y = y, .button = platform::MouseButton::Left});
    host.mouse_move({.x = right_x, .y = 500, .left_down = true});
    CHECK(host.mouse_cursor() == platform::MouseCursor::ResizeVertical);
    host.mouse_button(
        {.x = right_x, .y = 550, .button = platform::MouseButton::Left, .down = false});
    CHECK(host.mouse_cursor() == platform::MouseCursor::Arrow);
}

TEST_CASE("tab bar: changing the tab count cancels the gesture and its drop highlight") {
    auto fonts = system_fonts();
    REQUIRE(fonts);
    FontMeasurer measurer(*fonts);
    auto owner = std::make_unique<TabBar>(measurer);
    TabBar& bar = *owner;
    WidgetHost host(std::move(owner));
    host.set_bounds({0, 0, 800, 30});
    bar.set_tabs({{.title = "a.txt"}, {.title = "b.txt"}, {.title = "c.txt"}}, 0);
    int cancellations = 0;
    int drops = 0;
    bar.on_drag_cancel = [&] { ++cancellations; };
    bar.on_drop = [&](std::size_t, float, float) { ++drops; };
    host.mouse_button({.x = 10, .y = 15, .button = platform::MouseButton::Left});
    host.mouse_move({.x = 400, .y = 300, .left_down = true});
    REQUIRE(bar.dragging());
    SUBCASE("close the dragged tab") {
        bar.set_tabs({{.title = "b.txt"}, {.title = "c.txt"}}, 0);
    }
    SUBCASE("hide the tab bar") {
        bar.set_visible(false);
    }
    CHECK_FALSE(bar.dragging());
    CHECK(cancellations == 1);
    host.mouse_move({.x = 500, .y = 300, .left_down = true});
    host.mouse_button({.x = 500, .y = 300, .button = platform::MouseButton::Left, .down = false});
    CHECK(drops == 0);
    CHECK(cancellations == 1);
}
