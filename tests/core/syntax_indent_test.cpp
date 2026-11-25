// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/syntax_indent.hpp"

#include <doctest/doctest.h>

#include <array>
#include <string>

#include "core/document.hpp"

using namespace b3ed;

namespace {
SyntaxNewline newline_for(std::string_view source, IndentSyntax mode, IndentStyle style = {}) {
    SyntaxIndent cache;
    cache.reset(mode);
    const auto plan = cache.newline(PieceTree(source), source.size(), style, true);
    REQUIRE(plan);
    return *plan;
}
std::optional<std::string> closer_for(std::string_view source, IndentSyntax mode, char closer) {
    SyntaxIndent cache;
    cache.reset(mode);
    return cache.closing_indent(PieceTree(source), source.size(), closer);
}
}  // namespace

TEST_CASE(
    "syntax indent: C and C++ block openers ignore comments and preserve manual indentation") {
    for (const auto source : {"if (x) {", "if (x) { // explanation", "if (x) { /* note */"})
        CHECK(newline_for(source, IndentSyntax::Cpp).indent == "    ");
    CHECK(newline_for("  if (x) {", IndentSyntax::Cpp).indent == "      ");
    for (const auto source :
         {"// {", "/* {", "const char *s = \"{\";", "char c = '{';", "#define X {"})
        CHECK(newline_for(source, IndentSyntax::Cpp).indent.empty());
    CHECK(newline_for("if (x) {\n      custom();", IndentSyntax::Cpp).indent == "      ");
    CHECK(newline_for("if (x) {\n    // note", IndentSyntax::Cpp).indent == "    ");
}

TEST_CASE("syntax indent: C++ raw literals, digit separators and line splicing") {
    CHECK(newline_for("auto n = 1'000; if (n) {", IndentSyntax::Cpp).indent == "    ");
    const std::string raw = "auto s = u8R\"tag(\n{ } \" // [\n)tag\";\nif (x) {";
    CHECK(newline_for(raw, IndentSyntax::Cpp).indent == "    ");
    CHECK(newline_for("auto s = R\"tag(\n    {", IndentSyntax::Cpp).indent == "    ");
    CHECK(newline_for("#define X \\\n{", IndentSyntax::Cpp).indent.empty());
    CHECK(newline_for("// comment \\\n{", IndentSyntax::Cpp).indent.empty());
    CHECK(newline_for("auto s = \"escaped \\\n{", IndentSyntax::Cpp).indent.empty());
}

TEST_CASE("syntax indent: Python suites include async and multiline logical statements") {
    for (const auto source :
         {"if ready:", "elif ready:", "else:", "for x in xs:", "while ready:", "try:",
          "except Error:", "finally:", "with lock:", "def f():", "class C:", "match value:",
          "case value:", "async def f():", "async with lock:", "async for item in source:",
          "if ready: # explanation"})
        CHECK_MESSAGE(newline_for(source, IndentSyntax::Python).indent == "    ", source);
    CHECK(newline_for("  def f(\n      argument,\n  ):", IndentSyntax::Python).indent == "      ");
    CHECK(newline_for("if ready and \\\n    other:", IndentSyntax::Python).indent == "    ");
}

TEST_CASE("syntax indent: Python expressions, strings and comments do not introduce suites") {
    for (const auto source :
         {"value: int", "value = lambda x:", "text = ':'", "# if ready:", "if ready: pass",
          "if ready: print('x')",
          "async_value:", "gift:", "text = \"\"\"\nif ready:", "text = '''\nif ready:"})
        CHECK_MESSAGE(newline_for(source, IndentSyntax::Python).indent.empty(), source);
    CHECK(newline_for("text = r'''\nif ready:\n'''\nif actual:", IndentSyntax::Python).indent ==
          "    ");
    CHECK(newline_for("text = \"escaped \\\" :\"\nif actual:", IndentSyntax::Python).indent ==
          "    ");
}

TEST_CASE("syntax indent: hanging continuations keep manual columns and tabs") {
    for (const auto mode : {IndentSyntax::Cpp, IndentSyntax::Python}) {
        CHECK(newline_for("  call(", mode).indent == "      ");
        CHECK(newline_for("call(\n    first,", mode).indent == "    ");
        CHECK(newline_for("call(\n        manual,", mode).indent == "        ");
        CHECK(newline_for("\tcall(", mode, {.use_tabs = true, .width = 4}).indent == "\t\t");
        CHECK(newline_for("\tcall(\n      first,", mode, {.use_tabs = true, .width = 4}).indent ==
              "\t\t");
    }
    CHECK(newline_for("value = [", IndentSyntax::Python).indent == "    ");
    CHECK(newline_for("value = {'key':", IndentSyntax::Python).indent == "    ");
    CHECK(newline_for(R"(value = \)", IndentSyntax::Python).indent == "    ");
}

TEST_CASE("syntax indent: Python terminating statements dedent from their logical statement") {
    for (const auto source :
         {"    return value", "    raise Error()", "    break", "    continue", "    pass # note"})
        CHECK(newline_for(source, IndentSyntax::Python).indent.empty());
    CHECK(newline_for("    return (\n        value\n    )", IndentSyntax::Python).indent.empty());
    CHECK(newline_for("    return \\\n        value", IndentSyntax::Python).indent.empty());
    CHECK(newline_for("      pass", IndentSyntax::Python).indent == "  ");
    CHECK(newline_for("    return_value", IndentSyntax::Python).indent == "    ");
    CHECK(newline_for("    value = 'return'", IndentSyntax::Python).indent == "    ");
}

TEST_CASE("syntax indent: closers match nesting across comments and quoted delimiters") {
    for (const auto mode : {IndentSyntax::Cpp, IndentSyntax::Python}) {
        const auto indent = closer_for("  call(\n        ", mode, ')');
        REQUIRE(indent);
        CHECK(*indent == "  ");
        CHECK_FALSE(closer_for("  call(\n        ", mode, ']'));
        CHECK_FALSE(closer_for("  call(\n    value", mode, ')'));
        REQUIRE(closer_for("call(\n    ']'\n        ", mode, ')'));
    }
    const auto cpp = closer_for("  if (x) {\n    /* } */\n        ", IndentSyntax::Cpp, '}');
    REQUIRE(cpp);
    CHECK(*cpp == "  ");
    CHECK_FALSE(closer_for("  if (x) {\n    /*\n        ", IndentSyntax::Cpp, '}'));
    CHECK_FALSE(closer_for("call(\n    '''\n        ", IndentSyntax::Python, ')'));
}

TEST_CASE(
    "syntax indent: empty pair whitespace expands while a nonempty suffix aligns the closer") {
    const PieceTree text("  {  }");
    SyntaxIndent cache;
    cache.reset(IndentSyntax::Cpp);
    const auto expanded = cache.newline(text, 3, {}, true);
    REQUIRE(expanded);
    CHECK(expanded->indent == "      ");
    REQUIRE(expanded->closing_indent);
    CHECK(*expanded->closing_indent == "  ");
    CHECK(expanded->trim_end == 5);
    cache.begin_input();
    const auto disabled = cache.newline(text, 3, {}, false);
    REQUIRE(disabled);
    CHECK(disabled->indent == "  ");
    CHECK_FALSE(disabled->closing_indent);
    const PieceTree body("{ value;}");
    cache.reset(IndentSyntax::Cpp);
    const auto closed = cache.newline(body, 8, {}, true);
    REQUIRE(closed);
    CHECK(closed->indent.empty());
    CHECK_FALSE(closed->closing_indent);
}

TEST_CASE("syntax indent: earlier edits and undo invalidate cached multiline context") {
    std::string lines;
    for (int i = 0; i < 1000; ++i) lines += "if fake:\n";
    Document doc("'''\n" + lines + "'''\nif actual:");
    SyntaxIndent cache;
    cache.reset(IndentSyntax::Python);
    auto connection = doc.on_change().connect(
        [&](const DocumentChange& change) { cache.invalidate(change.changes); });
    auto plan = cache.newline(doc.text(), doc.text().size(), {}, true);
    REQUIRE(plan);
    CHECK(plan->indent == "    ");
    REQUIRE(doc.erase(0, 3));
    cache.begin_input();
    plan = cache.newline(doc.text(), doc.text().size(), {}, true);
    REQUIRE(plan);
    CHECK(plan->indent.empty());
    REQUIRE(doc.undo());
    cache.begin_input();
    plan = cache.newline(doc.text(), doc.text().size(), {}, true);
    REQUIRE(plan);
    CHECK(plan->indent == "    ");
    cache.begin_input();
    cache.warm(doc.text(), 0);  // переход назад не теряет последующие исправные точки
    cache.begin_input();
    plan = cache.newline(doc.text(), doc.text().size(), {}, true);
    REQUIRE(plan);
    CHECK(plan->indent == "    ");
}

TEST_CASE("syntax indent: bounded scans resume from checkpoints and reject excessive nesting") {
    std::string source;
    for (int i = 0; i < 10000; ++i) source += "value=0\n";
    source += "if ready:";
    const PieceTree text(source);
    SyntaxIndent cache;
    cache.reset(IndentSyntax::Python);
    CHECK_FALSE(cache.newline(text, text.size(), {}, true));
    cache.begin_input();
    const auto plan = cache.newline(text, text.size(), {}, true);
    REQUIRE(plan);
    CHECK(plan->indent == "    ");
    cache.reset(IndentSyntax::Cpp);
    const PieceTree deep(std::string(SyntaxIndent::kMaxDepth + 1, '('));
    CHECK_FALSE(cache.newline(deep, deep.size(), {}, true));
    cache.reset(IndentSyntax::None);
    CHECK_FALSE(cache.newline(text, 0, {}, true));
}

TEST_CASE("syntax indent: piece boundaries and UTF-8 do not change lexical context") {
    PieceTree text("/* note */\nif (α) {");
    text.insert(3, "λ");
    text.insert(0, "\n");
    SyntaxIndent cache;
    cache.reset(IndentSyntax::Cpp);
    const auto plan = cache.newline(text, text.size(), {}, true);
    REQUIRE(plan);
    CHECK(plan->indent == "    ");
}

TEST_CASE("syntax indent: manual whitespace prefixes do not inspect the long suffix") {
    const PieceTree text("call(\n" + std::string(1024 * 1024, ' ') + ")");
    CHECK(leading_whitespace_to(text, 8) == TextRange{6, 8});
    SyntaxIndent cache; cache.reset(IndentSyntax::Cpp);
    const auto plan = cache.newline(text, 8, {}, true); REQUIRE(plan);
    CHECK(plan->indent == "  "); CHECK_FALSE(plan->closing_indent); CHECK(plan->trim_end == 8);
    CHECK(leading_whitespace_to(text, 2) == TextRange{0, 0});
}

TEST_CASE("syntax indent: Java blocks and continuations ignore comments and literals") {
    for (const auto source : {"public class Main {", "record Point(int x) { // note", "void f() { /* } */"})
        CHECK(newline_for(source, IndentSyntax::Java).indent == "    ");
    for (const auto source : {"// {", "/* {", "String s = \"{\";", "char c = '{';", "String s = \"\"\"\n    {", "String s = \"\"\"\n    \\\"\"\" {"})
        CHECK_MESSAGE(newline_for(source, IndentSyntax::Java).indent == (std::string_view(source).find("\n") != std::string_view::npos ? "    " : ""), source);
    CHECK(newline_for("// note \\\nclass Main {", IndentSyntax::Java).indent == "    ");
    CHECK(newline_for("String s = \"\"\"\n{ /* ignored */\n\"\"\";\nclass Main {", IndentSyntax::Java).indent == "    ");
    CHECK(newline_for("call(\n    first,", IndentSyntax::Java).indent == "    ");
    CHECK(newline_for("  call(\n        first,", IndentSyntax::Java).indent == "        ");
    CHECK(closer_for("  class Main {\n    /* } */\n        ", IndentSyntax::Java, '}') == "  ");
    CHECK_FALSE(closer_for("class Main {\nString s = \"\"\"\n        ", IndentSyntax::Java, '}'));
    CHECK(newline_for("\tclass Main {", IndentSyntax::Java, {.use_tabs = true}).indent == "\t\t");
}
TEST_CASE("syntax indent: Java text block edits and undo invalidate cached context") {
    Document doc("String s = \"\"\"\n" + std::string(3000, 'x') + "\n\"\"\";\nclass Main {");
    SyntaxIndent cache; cache.reset(IndentSyntax::Java);
    auto connection = doc.on_change().connect([&](const DocumentChange& c) { cache.invalidate(c.changes); });
    auto plan = cache.newline(doc.text(), doc.text().size(), {}, true); REQUIRE(plan); CHECK(plan->indent == "    ");
    REQUIRE(doc.erase(doc.text().text().find("\"\"\";"), 3)); cache.begin_input();
    plan = cache.newline(doc.text(), doc.text().size(), {}, true); REQUIRE(plan); CHECK(plan->indent.empty());
    REQUIRE(doc.undo()); cache.begin_input();
    plan = cache.newline(doc.text(), doc.text().size(), {}, true); REQUIRE(plan); CHECK(plan->indent == "    ");
}
