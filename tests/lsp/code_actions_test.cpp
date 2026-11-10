// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/code_actions.hpp"

#include <doctest/doctest.h>

using namespace b3ed;
using namespace b3ed::lsp;

TEST_CASE("code actions: preserve resolve data, sort preferred first and keep disabled reasons") {
    const auto response = json::parse(R"json([
        {"title":"Regular","kind":"quickfix","edit":{}},
        {"title":"Unavailable","kind":"refactor","disabled":{"reason":"Select an expression"}},
        {"title":"Preferred","kind":"quickfix","isPreferred":true,"data":{"id":7,"nested":[null,"é",true]},"extra":"preserved"}
    ])json");
    REQUIRE(response);
    const auto actions = parse_code_actions(*response);
    REQUIRE(actions.size() == 3);
    CHECK(actions[0].title == "Preferred");
    CHECK(actions[0].raw == (*response->as_array())[2]);
    CHECK_FALSE(actions[0].edit);
    CHECK(actions[1].edit.has_value());
    CHECK(actions[2].disabled == "Select an expression");
    CHECK(parse_code_actions(json::Value(nullptr)).empty());
}

TEST_CASE("code actions: commands retain arguments and are only supported when advertised") {
    const auto response = json::parse(R"json([
        {"title":"Legacy","command":"app.quit","arguments":["file:///x",{"nested":[1,2]}]},
        {"title":"Combined","edit":{},"command":{"title":"Apply","command":"server.apply","arguments":[42]}},
        {"title":"Bad","edit":{},"command":{"command":"server.apply","arguments":42}}
    ])json");
    REQUIRE(response);
    const auto actions = parse_code_actions(*response);
    REQUIRE(actions.size() == 3);
    CHECK_FALSE(actions[0].literal);
    REQUIRE(actions[0].command);
    CHECK(actions[0].command->name == "app.quit");
    CHECK(actions[0].command->arguments.size() == 2);
    REQUIRE(actions[1].command);
    CHECK(actions[1].edit.has_value());
    CHECK(actions[2].disabled == "Invalid server command");
    const auto capabilities =
        json::parse(R"({"executeCommandProvider":{"commands":["app.quit"]}})");
    REQUIRE(capabilities);
    CHECK(command_supported(*actions[0].command, *capabilities));
    CHECK_FALSE(command_supported(*actions[1].command, *capabilities));
}

TEST_CASE(
    "code actions: kind filtering follows dot-separated hierarchy and retains legacy commands") {
    CHECK(action_kind_matches("source.organizeImports", "source"));
    CHECK(action_kind_matches("source.organizeImports.cpp", "source.organizeImports"));
    CHECK_FALSE(action_kind_matches("source.organizeImportsExtra", "source.organizeImports"));
    const auto response = json::parse(R"json([
        {"title":"Imports","kind":"source.organizeImports","edit":{}},
        {"title":"Fix","kind":"quickfix","edit":{}},
        {"title":"Legacy","command":"server.imports"},
        {"title":"Unknown","kind":"vendor.action","edit":{}}
    ])json");
    REQUIRE(response);
    CHECK(parse_code_actions(*response).size() == 4);
    const auto actions = parse_code_actions(*response, "source.organizeImports");
    REQUIRE(actions.size() == 2);
    CHECK(actions[0].title == "Imports");
    CHECK(actions[1].title == "Legacy");
}

TEST_CASE("code actions: malformed entries cannot cause a partial combined action") {
    const auto response = json::parse(R"json([
        null,42,{"title":""},{"title":"Bad command","command":"x","arguments":42},
        {"title":"Bad edit","edit":42,"command":{"command":"x"}},
        {"title":"Lazy\naction","data":7},
        {"title":"No reason","disabled":{}}
    ])json");
    REQUIRE(response);
    const auto actions = parse_code_actions(*response);
    REQUIRE(actions.size() == 3);
    CHECK(actions[0].title == "Lazy action");
    CHECK(actions[0].literal);
    CHECK(actions[1].disabled == "Invalid workspace edit");
    CHECK(actions[2].disabled == "Action is unavailable");
}
