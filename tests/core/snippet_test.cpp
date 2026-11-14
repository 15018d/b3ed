// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include "core/snippet_session.hpp"

using namespace b3ed;

TEST_CASE("snippets: numeric order, forward mirrors and final position") {
    const auto s = expand_snippet_text("$2 ${10:last} ${2:first} $0!");
    REQUIRE(s);
    CHECK(s->text == "first last first !");
    const auto initial = snippet_initial_selection(*s, 7);
    CHECK(initial.start() == 7);
    CHECK(initial.end() == 12);
    CHECK(s->fields.size() == 4);
    CHECK(expand_snippet_text("$0")->text.empty());
}

TEST_CASE("snippets: nested defaults are present in every parent mirror") {
    const auto s = expand_snippet_text("${1:pre ${2:é} post} / $1 / $2");
    REQUIRE(s);
    CHECK(s->text == "pre é post / pre é post / é");
    REQUIRE(s->fields.size() == 5);
    CHECK(s->fields[1].parents == std::vector<std::size_t>{0});
    CHECK(s->fields[3].parents == std::vector<std::size_t>{2});
    CHECK(s->fields[1].range.length() == 2);
}

TEST_CASE("snippets: escapes, choices, literal dollar and normalized indentation") {
    const auto s = expand_snippet_text(R"(\$1 \} \\ ${1|a\,b,c\|d,e\\f|} $1 price $ 5)");
    REQUIRE(s);
    CHECK(s->text == R"($1 } \ a,b a,b price $ 5)");
    REQUIRE(s->fields[0].choices);
    CHECK(*s->fields[0].choices == std::vector<std::string>{"a,b", "c|d", "e\\f"});
    const auto indented =
        expand_snippet_text("x\r\n\t${1:y}\r$0", {}, {.line_indent = "  ", .indent = {.width = 2}});
    REQUIRE(indented);
    CHECK(indented->text == "x\n    y\n  ");
}

TEST_CASE("snippets: supplied, missing and unknown variables") {
    const auto s = expand_snippet_text("$TM_FILENAME ${TM_DIRECTORY:fallback} $UNKNOWN $UNKNOWN $0",
                                       {{"TM_FILENAME", "file.cpp"}});
    REQUIRE(s);
    CHECK(s->text == "file.cpp fallback UNKNOWN UNKNOWN ");
    CHECK(expand_snippet_text("$X", {{"X", "a\r\nb\rc"}})->text == "a\nb\nc");
    CHECK_FALSE(expand_snippet_text("$X", {{"X", std::string("\xff", 1)}}));
    REQUIRE(s->fields.size() == 3);
    CHECK(s->fields[0].index == s->fields[1].index);
    CHECK(expand_snippet_text("$TM_FILENAME")->fields.empty());
    CHECK(expand_snippet_text("${CUSTOM:default}")->fields.empty());
    CHECK(expand_snippet_text("${CUSTOM:${1:editable}}")->fields.size() == 1);
}

TEST_CASE("snippets: variable and tabstop regex transformations") {
    const auto s = expand_snippet_text(
        R"(${TM_FILENAME/(.*)\..+$/${1:/upcase}/} ${1:hello_world} ${1/(.*)/${1:/camelcase}/})",
        {{"TM_FILENAME", "name.cpp"}});
    REQUIRE(s);
    CHECK(s->text == "NAME hello_world helloWorld");
    CHECK(s->fields.size() == 2);
    const auto global = expand_snippet_text(R"(${X/([a-z])/$1$1/gi})", {{"X", "ab AB"}});
    REQUIRE(global);
    CHECK(global->text == "aabb AABB");
    const auto slash = expand_snippet_text(R"(${X/\//-/g})", {{"X", "a/b/c"}});
    REQUIRE(slash);
    CHECK(slash->text == "a-b-c");
}

TEST_CASE("snippets: transform conditionals, absent captures and case operations") {
    const auto check = [](std::string_view format, std::string_view input, std::string_view want) {
        const auto compiled = compile_snippet_transform("(x)?", std::string(format), "");
        REQUIRE(compiled);
        const auto result = transform_snippet_value(**compiled, input);
        REQUIRE(result);
        CHECK(*result == want);
    };
    check("${1:+yes}", "x", "yes");
    check("${1:+yes}", "", "");
    check("${1:?yes:no}", "x", "yes");
    check("${1:?yes:no}", "", "no");
    check("${1:-none}", "x", "x");
    check("${1:none}", "", "none");
    const auto missing = expand_snippet_text(R"(${X/(no)/${1:?yes:no}/})", {{"X", "other"}});
    REQUIRE(missing);
    CHECK(missing->text == "no");
    const std::vector<std::pair<std::string, std::string>> cases{
        {"upcase", "HELLO_WORLD"},   {"downcase", "hello_world"},  {"capitalize", "Hello_world"},
        {"camelcase", "helloWorld"}, {"pascalcase", "HelloWorld"}, {"snakecase", "hello_world"},
        {"kebabcase", "hello-world"}};
    for (const auto& [op, want] : cases) {
        const auto s = expand_snippet_text("${X/(.*)/${1:/" + op + "}/}", {{"X", "hello_world"}});
        REQUIRE(s);
        CHECK(s->text == want);
    }
    CHECK(expand_snippet_text(R"(${X/(.*)/${1:/camelcase}/})", {{"X", "helloWorld"}})->text ==
          "helloWorld");
    CHECK(expand_snippet_text(R"(${X/^x/y/g})", {{"X", "x\nx"}})->text == "y\nx");
    CHECK(expand_snippet_text(R"(${X/^x/y/gm})", {{"X", "x\nx"}})->text == "y\ny");
    const auto unicode = expand_snippet_text(R"(${X/(.*)/${1:/upcase}/})", {{"X", "привет é"}});
    REQUIRE(unicode);
    CHECK(unicode->text == "ПРИВЕТ É");
}

TEST_CASE("snippets: malformed, recursive and oversized inputs fail atomically") {
    for (const auto* source : {"${1", "${1|a,b}", "${1/(x)/x/z}", "${1/[/x/}", "${1:$1}",
                               "${1:$2}${2:$1}", "${1/(x)/${1:/unknown}/}"}) {
        INFO(source);
        CHECK_FALSE(expand_snippet_text(source));
    }
    CHECK_FALSE(expand_snippet_text(std::string(65537, 'x')));
    CHECK_FALSE(expand_snippet_text(std::string("\xff", 1)));
    CHECK_FALSE(expand_snippet_text("$X", {{"X", std::string(kMaxSnippetBytes + 1, 'x')}}));
    std::string fields;
    for (int i = 0; i < 513; ++i) fields += "$1";
    CHECK_FALSE(expand_snippet_text(fields));
    std::string deep;
    for (int i = 1; i < 70; ++i) deep += "${" + std::to_string(i) + ":";
    deep += "x";
    deep.append(69, '}');
    CHECK_FALSE(expand_snippet_text(deep));
    // Даже патологический regex завершается по бюджету PCRE2.
    const auto regex = compile_snippet_transform("(*NO_AUTO_POSSESS)(x+)+$", "$0", "");
    REQUIRE(regex);
    CHECK_FALSE(transform_snippet_value(**regex, std::string(100, 'x') + "!"));
}
