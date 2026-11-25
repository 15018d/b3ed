// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "syntax/symbols.hpp"

#include <doctest/doctest.h>
#include <tree_sitter/api.h>

#include <memory>

#include "syntax/highlighter.hpp"
using namespace b3ed;
using namespace b3ed::syntax;
namespace {
SymbolIndex symbols(std::string_view id, std::string_view source,
                    const std::function<bool()>& cancelled = {}) {
    const auto language = Languages::builtin().get(id);
    REQUIRE(language);
    REQUIRE(language->query());
    REQUIRE(language->symbol_query());
    const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(),
                                                                        ts_parser_delete);
    REQUIRE(ts_parser_set_language(parser.get(), language->grammar()));
    const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
        ts_parser_parse_string(parser.get(), nullptr, source.data(),
                               static_cast<std::uint32_t>(source.size())),
        ts_tree_delete);
    REQUIRE(tree);
    auto index = collect_symbols(*language, tree.get(), PieceTree(source), cancelled);
    REQUIRE(index);
    return std::move(*index);
}
const DocumentSymbol& named(const SymbolIndex& index, std::string_view name) {
    const auto found = std::ranges::find(index.entries, name, &DocumentSymbol::name);
    REQUIRE(found != index.entries.end());
    return *found;
}
void wait_symbols(Highlighter& parser) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!parser.symbols_current() && std::chrono::steady_clock::now() < deadline)
        (void)parser.wait_ready(std::chrono::milliseconds(20));
    REQUIRE(parser.symbols_current());
}
}  // namespace
TEST_CASE("symbols: every bundled language provides a valid outline query") {
    for (const auto& spec : Languages::builtin().specs()) {
        INFO(spec.id);
        const auto language = Languages::builtin().get(spec.id);
        REQUIRE(language);
        REQUIRE(language->query());
        REQUIRE(language->error().empty());
        REQUIRE(language->symbol_query());
    }
}
TEST_CASE("symbols: C and C++ declarations exclude calls, comments and anonymous types") {
    const std::string cpp =
        "namespace demo {\nclass Box { public: Box(); ~Box(); int method(int); };\n"
        "int Box::method(int x) { call(); return x; }\nusing Alias = Box;\n}\n// void fake();\n";
    const auto index = symbols("cpp", cpp);
    CHECK_FALSE(index.truncated);
    CHECK(index.entries.size() == 7);
    CHECK(named(index, "demo").kind == "module");
    CHECK(named(index, "Box").container == "demo");
    CHECK(named(index, "method").container == "Box");
    CHECK(named(index, "Box::method").container == "demo");
    CHECK(named(index, "~Box").kind == "function");
    CHECK(named(index, "Alias").kind == "type");
    CHECK(std::ranges::none_of(index.entries,
                               [](const auto& s) { return s.name == "call" || s.name == "fake"; }));
    const auto c = symbols("c",
                           "struct Point { int x; };\ntypedef int Number;\nint *create(void) { "
                           "return 0; }\nvoid declare(void);\n");
    CHECK(c.entries.size() == 4);
    CHECK(named(c, "Point").kind == "struct");
    CHECK(named(c, "Number").kind == "type");
    CHECK(named(c, "create").line == 2);
}
TEST_CASE("symbols: Java classes, nested records, methods, constructors and fields") {
    const auto index = symbols("java",
                               "class Main {\n int a, b;\n Main() {}\n void run() { call(); }\n "
                               "record Point(int x) { Point {} }\n}\n");
    CHECK_FALSE(index.truncated);
    CHECK(index.entries.size() == 7);
    CHECK(named(index, "run").kind == "method");
    CHECK(named(index, "run").container == "Main");
    CHECK(named(index, "a").kind == "field");
    CHECK(named(index, "b").kind == "field");
    CHECK(named(index, "Point").container == "Main");
}
TEST_CASE("symbols: Python Unicode definitions and nested functions retain byte positions") {
    const std::string source =
        "# Заголовок\nclass Пример:\n    async def метод(self):\n        def inner():\n            "
        "pass\n        inner()\n";
    const auto index = symbols("python", source);
    REQUIRE(index.entries.size() == 3);
    const auto& method = named(index, "метод");
    CHECK(method.container == "Пример");
    CHECK(method.line == 2);
    CHECK(method.selection.start == source.find("метод"));
    CHECK(method.selection.length() == std::string("метод").size());
    CHECK(named(index, "inner").container == "метод");
}
TEST_CASE("symbols: Go and Bash functions and Makefile targets") {
    const auto go = symbols(
        "go", "package demo\ntype Box struct{}\nfunc (b Box) Run() {}\nfunc Main() { call() }\n");
    CHECK(go.entries.size() == 3);
    CHECK(named(go, "Box").kind == "type");
    CHECK(named(go, "Run").kind == "method");
    const auto bash =
        symbols("bash", "# fake() {}\nhello() { echo world; }\nfunction other { hello; }\n");
    CHECK(bash.entries.size() == 2);
    CHECK(named(bash, "hello").kind == "function");
    const auto make = symbols("make", "# ignored:\nall clean: input\n\t@echo hello\n");
    CHECK(make.entries.size() == 2);
    CHECK(named(make, "all").kind == "target");
    CHECK(named(make, "clean").kind == "target");
}
TEST_CASE("symbols: XML element hierarchy ignores closing tags, comments and CDATA") {
    const auto index = symbols("xml",
                               "<?xml version='1.0'?>\n<root><p:child xmlns:p='x'/><!-- <fake/> "
                               "--><![CDATA[<fake/>]]><узел/></root>");
    REQUIRE(index.entries.size() == 3);
    CHECK(named(index, "root").kind == "element");
    CHECK(named(index, "p:child").container == "root");
    CHECK(named(index, "узел").container == "root");
}
TEST_CASE("symbols: Markdown sections and JSON properties") {
    const auto markdown =
        symbols("markdown", "# Root\n\n## Child\n\n```cpp\nvoid fake();\n```\n\nOther\n=====\n");
    REQUIRE(markdown.entries.size() == 3);
    CHECK(named(markdown, "Root").kind == "heading");
    CHECK(named(markdown, "Child").container.empty());
    CHECK(named(markdown, "Other").container.empty());
    const auto json = symbols("json", R"({"root":{"child":1},"text":"fake"})");
    REQUIRE(json.entries.size() == 3);
    CHECK(named(json, "\"child\"").container == "\"root\"");
}
TEST_CASE("symbols: count limits return a bounded partial outline") {
    std::string source;
    for (std::size_t i = 0; i < SymbolIndex::kMaxSymbols + 100; ++i)
        source += "def f" + std::to_string(i) + "(): pass\n";
    const auto index = symbols("python", source);
    CHECK(index.truncated);
    CHECK(index.entries.size() <= SymbolIndex::kMaxSymbols);
    CHECK_FALSE(index.entries.empty());
}
TEST_CASE("symbols: cancelled collection returns no partial data") {
    const auto language = Languages::builtin().get("python");
    REQUIRE(language);
    const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(),
                                                                        ts_parser_delete);
    REQUIRE(ts_parser_set_language(parser.get(), language->grammar()));
    const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
        ts_parser_parse_string(parser.get(), nullptr, "def f(): pass", 13), ts_tree_delete);
    REQUIRE(tree);
    CHECK_FALSE(
        collect_symbols(*language, tree.get(), PieceTree("def f(): pass"), [] { return true; }));
}
TEST_CASE("symbols: incremental batches, undo and redo publish only current positions") {
    SyntaxService service({});
    auto doc = std::make_shared<Document>("class Outer:\n    def old(self): pass\n");
    const auto language = Languages::builtin().get("python");
    REQUIRE(language);
    Highlighter parser(service, language, doc, true);
    wait_symbols(parser);
    const auto check = [&] {
        wait_symbols(parser);
        const auto expected = symbols("python", doc->text().text());
        CHECK(parser.symbols().entries == expected.entries);
    };
    check();
    const auto pos = doc->text().text().find("old");
    const std::vector<TextEdit> edits{{0, 0, "# note\n"}, {pos, 3, "новое"}};
    REQUIRE(doc->apply(edits));
    CHECK_FALSE(parser.symbols_current());
    CHECK(parser.symbols().entries.empty());
    check();
    REQUIRE(doc->undo());
    check();
    REQUIRE(doc->redo());
    check();
    for (int i = 0; i < 60; ++i) REQUIRE(doc->insert(0, "#\n"));
    check();
}
TEST_CASE("symbols: malformed symbol query contracts are rejected") {
    const auto base = Languages::builtin().get("python");
    REQUIRE(base);
    for (const auto query :
         {"(identifier) @name", "(identifier) @symbol.unknown", "(identifier) @extra",
          "((identifier) @name (#eq? @name \"x\")) @symbol.type",
          "(no_such_node) @name @symbol.type"}) {
        auto spec = base->spec();
        spec.symbol_queries = {query};
        Language language(spec);
        CHECK_FALSE(language.query());
        CHECK_FALSE(language.symbol_query());
        CHECK_FALSE(language.error().empty());
    }
}

TEST_CASE("symbols: XML Unicode names are independent of locale and compare in full") {
    const auto language = Languages::builtin().get("xml");
    REQUIRE(language);
    const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(),
                                                                        ts_parser_delete);
    REQUIRE(ts_parser_set_language(parser.get(), language->grammar()));
    for (const auto source : {"<узел><日本語/><á/><𐀀/></узел>", "<root><A></A><Ł></Ł></root>"}) {
        const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
            ts_parser_parse_string(parser.get(), nullptr, source,
                                   static_cast<std::uint32_t>(std::string_view(source).size())),
            ts_tree_delete);
        REQUIRE(tree);
        CHECK_FALSE(ts_node_has_error(ts_tree_root_node(tree.get())));
    }
    const std::string source = "<root><A></Ł></root>";
    const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
        ts_parser_parse_string(parser.get(), nullptr, source.data(),
                               static_cast<std::uint32_t>(source.size())),
        ts_tree_delete);
    REQUIRE(tree);
    CHECK(ts_node_has_error(ts_tree_root_node(tree.get())));
}
