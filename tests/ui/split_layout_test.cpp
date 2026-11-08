// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <optional>
#include <vector>

#include "render/text/font_set.hpp"
#include "ui/split_layout.hpp"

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
