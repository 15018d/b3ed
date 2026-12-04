// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "ui/document_view.hpp"

#include <doctest/doctest.h>

#include "core/utf8.hpp"
#include "plugins/document_view.hpp"
#include "ui/editor_controller.hpp"
using namespace b3ed;
using namespace b3ed::ui;
namespace {
plugins::DocumentViewSpec spec(std::string_view text) {
    const auto value = json::parse(text);
    REQUIRE(value);
    const auto parsed = plugins::parse_document_view(*value);
    REQUIRE(parsed);
    return *parsed;
}
}  // namespace
TEST_CASE("document view: Unicode copy, table columns and font changes preserve logical text") {
    auto fonts = render::FontSet::load("monospace", 16);
    REQUIRE(fonts);
    FontMeasurer measurer(*fonts);
    MemoryClipboard clipboard;
    auto data = spec(
        R"({"blocks":[{"kind":"heading","spans":[{"text":"Привет é🙂"}]},{"kind":"table_row","spans":[],"cells":[[{"text":"A"}],[{"text":"B"}]]},{"kind":"table_row","spans":[],"cells":[[{"text":"one"}],[{"text":"two"}]]}]})");
    DocumentView view(data, measurer, &clipboard);
    view.set_bounds({0, 0, 160, 100});
    view.perform(DocumentView::Action::SelectAll);
    view.perform(DocumentView::Action::Copy);
    CHECK(clipboard.text() == "Привет é🙂\n\nA\tB\none\ttwo\n");
    const auto generation = measurer.revision();
    auto other = render::FontSet::load("monospace", 19);
    REQUIRE(other);
    measurer.set_fonts(*other);
    CHECK(measurer.revision() > generation);
    view.layout();
    view.perform(DocumentView::Action::Copy);
    CHECK(utf8::is_valid(clipboard.text()));
    CHECK(clipboard.text().find("one\ttwo") != std::string::npos);
}
TEST_CASE(
    "document view: keyboard navigation targets source and updates preserve the visible block") {
    auto fonts = render::FontSet::load("monospace", 16);
    REQUIRE(fonts);
    FontMeasurer measurer(*fonts);
    MemoryClipboard clipboard;
    auto data = spec(
        R"({"blocks":[{"kind":"heading","spans":[{"text":"First"}],"source":{"start":0,"finish":5}},{"kind":"heading","spans":[{"text":"Second"}],"source":{"start":6,"finish":12}}],"navigation":[{"label":"First","group":"Outline","source":{"start":0,"finish":5}},{"label":"Second","group":"Outline","source":{"start":6,"finish":12}}]})");
    DocumentView view(data, measurer, &clipboard);
    view.set_bounds({0, 0, 600, 150});
    std::optional<plugins::SourceRange> target;
    view.on_navigate = [&](auto source) { target = source; };
    view.perform(DocumentView::Action::Next);
    view.perform(DocumentView::Action::Activate);
    REQUIRE(target);
    CHECK(target->start == 6);
    data.navigation.clear();
    for (std::size_t i = 2; i < 100; ++i) {
        plugins::DocumentBlock block;
        block.spans.push_back({"Paragraph " + std::to_string(i)});
        block.source = {i * 100, i * 100 + 10};
        data.blocks.push_back(std::move(block));
    }
    view.set_document(data, true);
    view.perform(DocumentView::Action::PageDown);
    view.perform(DocumentView::Action::PageDown);
    platform::MouseButtonEvent click{.x = 100,
                                     .y = 50,
                                     .button = platform::MouseButton::Left,
                                     .clicks = 1,
                                     .mods = platform::kModNone,
                                     .down = true};
    view.on_mouse_down(click);
    view.on_mouse_up(click);
    REQUIRE(target);
    const auto before = target->start;
    for (auto& block : data.blocks)
        if (block.source) {
            block.source->start += 1000;
            block.source->finish += 1000;
        }
    plugins::DocumentBlock inserted;
    inserted.spans.push_back({"Inserted before everything"});
    inserted.source = {0, 20};
    data.blocks.insert(data.blocks.begin(), std::move(inserted));
    view.set_document(data, false);
    view.on_mouse_down(click);
    view.on_mouse_up(click);
    REQUIRE(target);
    CHECK(target->start == before + 1000);
}

TEST_CASE("document view: cancelling a mouse press does not navigate on a later release") {
    auto fonts = render::FontSet::load("monospace", 16);
    REQUIRE(fonts);
    FontMeasurer measurer(*fonts);
    auto data = spec(
        R"({"blocks":[{"kind":"paragraph","spans":[{"text":"Go to source"}],"source":{"start":0,"finish":10}}]})");
    DocumentView view(data, measurer);
    view.set_bounds({0, 0, 300, 100});
    int navigations = 0;
    view.on_navigate = [&](auto) { ++navigations; };
    const platform::MouseButtonEvent click{
        .x = 50, .y = measurer.line_height(), .button = platform::MouseButton::Left};
    REQUIRE(view.on_mouse_down(click));
    view.on_mouse_cancel();
    view.on_mouse_up(click);
    CHECK(navigations == 0);
    REQUIRE(view.on_mouse_down(click));
    view.on_mouse_up(click);
    CHECK(navigations == 1);
}

TEST_CASE(
    "document view: narrow previews keep reading space and outline can be opened explicitly") {
    auto fonts = render::FontSet::load("monospace", 16);
    REQUIRE(fonts);
    FontMeasurer measurer(*fonts);
    const auto data = spec(
        R"({"blocks":[{"kind":"heading","spans":[{"text":"Title"}],"source":{"start":0,"finish":7}}],"navigation":[{"label":"Title","group":"Outline","source":{"start":0,"finish":7}}]})");
    DocumentView view(data, measurer);
    view.set_bounds({0, 0, 400, 200});
    REQUIRE(view.has_navigation());
    CHECK_FALSE(view.navigation_visible());
    view.toggle_navigation();
    CHECK(view.navigation_visible());
    view.set_document(data, false);
    CHECK(view.navigation_visible());
    view.toggle_navigation();
    CHECK_FALSE(view.navigation_visible());
    view.perform(DocumentView::Action::FocusNext);
    CHECK(view.navigation_visible());
    std::optional<plugins::SourceRange> target;
    view.on_navigate = [&](auto range) { target = range; };
    view.perform(DocumentView::Action::Activate);
    REQUIRE(target);
    CHECK(target->finish == 7);
    DocumentView wide(data, measurer);
    wide.set_bounds({0, 0, 1000, 200});
    CHECK(wide.navigation_visible());
    wide.set_bounds({0, 0, 400, 200});
    CHECK_FALSE(wide.navigation_visible());
}
