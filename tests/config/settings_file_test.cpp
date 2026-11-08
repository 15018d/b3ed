// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <fstream>
#include <string>

#include "config/settings_file.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using config::with_setting;

namespace {
std::string apply(std::string_view text, std::string_view key, json::Value v) {
    auto r = with_setting(text, key, v);
    REQUIRE_MESSAGE(r, (r ? "" : r.error().message));
    return *r;
}
}  // namespace

TEST_CASE("settings_file: replaces values in place, keeping comments and layout") {
    const std::string text = R"(// мои настройки
{
    "font_size": 16,   // крупнее
    /* перенос */ "word_wrap": false,
    "tab_size": 2
}
)";
    CHECK(apply(text, "word_wrap", true) == R"(// мои настройки
{
    "font_size": 16,   // крупнее
    /* перенос */ "word_wrap": true,
    "tab_size": 2
}
)");
    CHECK(apply(text, "font_size", 18.5).find("\"font_size\": 18.5,   // крупнее") != std::string::npos);
    CHECK(apply(R"({"a": {"nested": [1, 2]}, "b": 1})", "a", "x") == R"({"a": "x", "b": 1})");
}

TEST_CASE("settings_file: inserts new keys in the file's comma style") {
    CHECK(apply("{\n    \"a\": 1\n}\n", "auto_save", "after_delay") ==
          "{\n    \"a\": 1,\n    \"auto_save\": \"after_delay\"\n}\n");
    CHECK(apply("{\n    \"a\": 1, // c\n}\n", "b", 2) == "{\n    \"a\": 1,\n    \"b\": 2, // c\n}\n");  // висячая запятая
    CHECK(apply("{}", "b", true) == "{\n    \"b\": true\n}");
    CHECK(apply("// only a comment\n", "b", true) == "// only a comment\n{\n    \"b\": true\n}\n");
    CHECK(apply("", "b", 1) == "{\n    \"b\": 1\n}\n");
    // Результат всегда читается и содержит нужное значение.
    for (const char* t : {"{\"a\": 1}", "{\"a\": 1,}", "{\n}", "{ /* x */ }"}) {
        auto parsed = json::parse(apply(t, "k", "v"));
        REQUIRE(parsed);
        CHECK(*parsed->find("k")->as_string() == "v");
    }
}

TEST_CASE("settings_file: refuses to touch broken files") {
    CHECK_FALSE(with_setting("{\"a\": 1,,}", "b", 1));
    CHECK_FALSE(with_setting("[1, 2]", "b", 1));
}

TEST_CASE("settings_file: writes files atomically, creating directories") {
    test::TempDir dir;
    const auto path = dir.path() / "b3ed" / "settings.json";
    REQUIRE(config::write_user_setting(path, "auto_save", "after_delay"));
    REQUIRE(config::write_user_setting(path, "auto_save", "off"));
    std::ifstream in(path);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    auto parsed = json::parse(text);
    REQUIRE(parsed);
    CHECK(*parsed->find("auto_save")->as_string() == "off");
    CHECK(text.starts_with("// b3ed user settings"));
}
