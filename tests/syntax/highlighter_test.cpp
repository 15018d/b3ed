// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/document.hpp"
#include "syntax/highlighter.hpp"
#include "syntax/builtin_resources.hpp"
#include "packages/registry.hpp"

using namespace b3ed;
using namespace b3ed::syntax;
using namespace std::chrono_literals;

namespace {

// Уведомления потока разбора → ожидание в тесте.
struct Waiter {
    std::mutex m;
    std::condition_variable cv;
    void notify() {
        const std::scoped_lock lock(m);
        cv.notify_all();
    }
    // Ждать, пока подсветка не заберёт свежий разбор.
    bool until_ready(Highlighter& h) {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < deadline) {
            if (h.poll()) return true;
            std::unique_lock lock(m);
            cv.wait_for(lock, 20ms);
        }
        return false;
    }
};

// Стиль байта offset (kDefault — без раскраски).
Style style_at(Highlighter& h, const Document& doc, std::size_t offset) {
    std::vector<StyleSpan> spans;
    h.styles(doc.text(), 0, doc.text().size(), spans);
    for (const StyleSpan& s : spans)
        if (offset >= s.start && offset < s.end) return s.style;
    return Style::kDefault;
}

std::size_t pos(const Document& doc, std::string_view needle) { return doc.text().text().find(needle); }

}  // namespace

TEST_CASE("syntax: every built-in highlights query compiles") {
    for (const LanguageSpec& spec : Languages::builtin().specs()) {
        CAPTURE(spec.id);
        const auto lang = Languages::builtin().get(spec.id);
        REQUIRE(lang);
        CHECK(lang->error().empty());
        CHECK(lang->query() != nullptr);
    }
    CHECK(Languages::builtin().get("cobol") == nullptr);
}

TEST_CASE("syntax: package catalogs own metadata, queries and grammar lifetimes") {
    const auto builtin = builtin_language_resources();
    const auto native = builtin.grammar("b3ed.c-cpp", "c");
    REQUIRE(native);
    auto lifetime = std::make_shared<int>(42);
    const std::weak_ptr<int> observed = lifetime;
    std::unique_ptr<Languages> catalog;
    {
        packages::Registry registry;
        REQUIRE(registry.add(R"({"schema_version":1,"id":"example.c","name":"Example C",
            "languages":[{"id":"demo","name":"Demo C","scope":"source.demo","grammar":"native",
                "extensions":["demo"],"highlights":["queries/base.scm","queries/special.scm"]}]})"));
        LanguageResources resources;
        resources.grammar = [factory = native->factory, lifetime](std::string_view, std::string_view) -> Result<GrammarResource> {
            return GrammarResource{factory, lifetime};
        };
        resources.query = [](std::string_view, std::string_view resource) -> Result<std::string> {
            if (resource == "queries/base.scm") return std::string("(identifier) @variable\n(number_literal) @number");
            return std::string("((identifier) @constant (#eq? @constant \"special\"))");
        };
        auto result = Languages::create(registry, resources);
        REQUIRE(result);
        catalog = std::move(*result);
    }
    lifetime.reset();
    CHECK_FALSE(observed.expired());
    CHECK(catalog->detect("test.demo", "") == "demo");
    auto language = catalog->get("demo");
    REQUIRE(language);
    CHECK(language->error().empty());
    CHECK(language->spec().package == "example.c");
    catalog.reset();
    CHECK_FALSE(observed.expired());
    {
        Waiter waiter;
        SyntaxService service([&] { waiter.notify(); });
        auto doc = std::make_shared<Document>("int special = 42;", LineEnding::LF);
        Highlighter highlighter(service, language, doc);
        REQUIRE(waiter.until_ready(highlighter));
        CHECK(style_at(highlighter, *doc, pos(*doc, "special")) == Style::kConstant);
        CHECK(style_at(highlighter, *doc, pos(*doc, "42")) == Style::kNumber);
    }
    language.reset();
    CHECK(observed.expired());
}

TEST_CASE("syntax: package resource failures never return a partial catalog") {
    const auto& registry = packages::builtin_registry();
    auto resources = builtin_language_resources();
    resources.query = [](std::string_view, std::string_view) -> Result<std::string> { return Error{0, "Missing query"}; };
    CHECK_FALSE(Languages::create(registry, resources));
    resources = builtin_language_resources();
    resources.grammar = [](std::string_view, std::string_view) -> Result<GrammarResource> { return GrammarResource{}; };
    CHECK_FALSE(Languages::create(registry, resources));
    for (const auto& text : {std::string{}, std::string(256 * 1024 + 1, 'x'), std::string("\xFF")}) {
        resources = builtin_language_resources();
        resources.query = [&](std::string_view, std::string_view) -> Result<std::string> { return text; };
        CHECK_FALSE(Languages::create(registry, resources));
    }
    CHECK_FALSE(Languages::create(registry, {}));
    CHECK(Languages::builtin().get("cpp"));
}

TEST_CASE("syntax: closing package documents mid-parse retains the compiled language") {
    const auto native = builtin_language_resources().grammar("b3ed.c-cpp", "c");
    REQUIRE(native);
    packages::Registry registry;
    REQUIRE(registry.add(R"({"schema_version":1,"id":"example.c","name":"Example C",
        "languages":[{"id":"demo","name":"Demo","scope":"source.demo","grammar":"c","highlights":["q"]}]})"));
    std::vector<std::weak_ptr<const Language>> retired;
    {
        SyntaxService service([] {});
        for (int index = 0; index < 20; ++index) {
            auto resources = builtin_language_resources();
            resources.grammar = [factory = native->factory](std::string_view, std::string_view) -> Result<GrammarResource> {
                return GrammarResource{factory, std::make_shared<int>(42)};
            };
            resources.query = [](std::string_view, std::string_view) -> Result<std::string> { return std::string("(identifier) @variable"); };
            auto catalog = Languages::create(registry, resources);
            REQUIRE(catalog);
            auto language = (*catalog)->get("demo");
            retired.push_back(language);
            auto doc = std::make_shared<Document>(std::string(10000, ' ') + "int value;", LineEnding::LF);
            Highlighter highlighter(service, language, doc);
            REQUIRE(doc->insert(0, "// edit\n"));
            language.reset();
            catalog->reset();
            CHECK_FALSE(retired.back().expired());
        }
    }
    for (const auto& language : retired) CHECK(language.expired());
}

TEST_CASE("syntax: package query budgets apply to individual languages and complete catalogs") {
    const auto native = builtin_language_resources().grammar("b3ed.c-cpp", "c");
    REQUIRE(native);
    const auto large_query = std::string(256 * 1024, ' ');
    LanguageResources resources;
    resources.grammar = [factory = native->factory](std::string_view, std::string_view) -> Result<GrammarResource> {
        return GrammarResource{factory, {}};
    };
    resources.query = [&](std::string_view, std::string_view) -> Result<std::string> { return large_query; };
    packages::Registry oversized;
    REQUIRE(oversized.add(R"({"schema_version":1,"id":"example.large","name":"Large",
        "languages":[{"id":"large","name":"Large","scope":"source.large","grammar":"c",
            "highlights":["q1","q2","q3"]}]})"));
    CHECK_FALSE(Languages::create(oversized, resources));
    packages::Registry registry;
    json::Array definitions;
    for (int index = 0; index < 17; ++index) {
        json::Object definition;
        definition.set("id", "language" + std::to_string(index));
        definition.set("name", "Language");
        definition.set("scope", "source.demo");
        definition.set("grammar", "c");
        json::Array highlights;
        highlights.emplace_back("q");
        definition.set("highlights", std::move(highlights));
        definitions.emplace_back(std::move(definition));
    }
    json::Object manifest;
    manifest.set("schema_version", 1);
    manifest.set("id", "example.budget");
    manifest.set("name", "Budget");
    manifest.set("languages", std::move(definitions));
    REQUIRE(registry.add(json::write(manifest)));
    CHECK_FALSE(Languages::create(registry, resources));
}

TEST_CASE("syntax: language detection") {
    const Languages& l = Languages::builtin();
    CHECK(l.detect("src/main.cpp", "") == "cpp");
    CHECK(l.detect("a/B.HPP", "") == "cpp");
    CHECK(l.detect("x.h", "") == "c");
    CHECK(l.detect("/home/me/.bashrc", "") == "bash");
    CHECK(l.detect("tool", "#!/usr/bin/env python3") == "python");
    CHECK(l.detect("tool", "#!/usr/bin/env -S python3 --flag") == "python");
    CHECK(l.detect("run", "#!/bin/bash -e") == "bash");
    CHECK_FALSE(l.detect("README", "hello"));
    CHECK(l.detect("x.h", "", {{"*.h", "cpp"}}) == "cpp");    // ассоциация пользователя
    CHECK_FALSE(l.detect("x.c", "", {{"*.c", "plain"}}));     // явное «без подсветки»
}

TEST_CASE("syntax: unbundled languages remain plain text and expose no native resources") {
    auto& languages = Languages::builtin();
    for (const auto path : {"main.rs", "main.js", "view.jsx", "module.mjs", "module.cjs",
                           "main.ts", "module.mts", "module.cts", "types.d.ts", "view.tsx", "VIEW.TSX"}) {
        CAPTURE(path);
        CHECK_FALSE(languages.detect(path, ""));
    }
    CHECK_FALSE(languages.detect("tool", "#!/usr/bin/env -S node --flag"));
    CHECK_FALSE(languages.detect("main.ts", "", {{"*.ts", "typescript"}}));
    const auto resources = builtin_language_resources();
    for (const auto id : {"rust", "javascript", "typescript", "tsx"}) {
        CAPTURE(id);
        CHECK_FALSE(languages.get(id));
    }
    CHECK_FALSE(resources.grammar("b3ed.rust", "rust"));
    CHECK_FALSE(resources.query("b3ed.rust", "queries/rust.scm"));
    CHECK_FALSE(resources.grammar("b3ed.typescript", "javascript"));
    CHECK_FALSE(resources.grammar("b3ed.typescript", "typescript"));
    CHECK_FALSE(resources.grammar("b3ed.typescript", "tsx"));
    CHECK_FALSE(resources.query("b3ed.typescript", "queries/typescript.scm"));
}

TEST_CASE("syntax: C++ highlighting, nested captures, predicates, edits before reparse") {
    Waiter waiter;
    SyntaxService service([&] { waiter.notify(); });
    auto doc = std::make_shared<Document>("int main() {\n  return MAX_SIZE + 42; // done\n}\nconst char* s = \"a\\n\";\n",
                                          LineEnding::LF);
    const auto cpp = Languages::builtin().get("cpp");
    REQUIRE(cpp);
    Highlighter h(service, cpp, doc);
    REQUIRE(h.wait_ready(std::chrono::seconds(5)));  // маленький файл — разбор за миллисекунды
    CHECK(h.ready());
    const std::uint64_t rev = h.revision();

    CHECK(style_at(h, *doc, pos(*doc, "return")) == Style::kKeyword);
    CHECK(style_at(h, *doc, pos(*doc, "42")) == Style::kNumber);
    CHECK(style_at(h, *doc, pos(*doc, "done")) == Style::kComment);
    CHECK(style_at(h, *doc, pos(*doc, "MAX_SIZE")) == Style::kConstant);  // #match? "^[A-Z][A-Z\\d_]*$"
    CHECK(style_at(h, *doc, pos(*doc, "main")) == Style::kFunction);
    CHECK(style_at(h, *doc, pos(*doc, "\"a")) == Style::kString);
    CHECK(style_at(h, *doc, pos(*doc, "\\n")) == Style::kString);  // запрос C escape не размечает

    // Правка: подсветка сдвигается сразу (дерево UI отредактировано), до нового разбора.
    REQUIRE(doc->insert(0, "// x\n"));
    CHECK(style_at(h, *doc, pos(*doc, "return")) == Style::kKeyword);
    REQUIRE(waiter.until_ready(h));
    CHECK(h.revision() > rev);
    CHECK(style_at(h, *doc, 1) == Style::kComment);

    // Строка-литерал появилась посреди кода — новый разбор её видит.
    REQUIRE(doc->insert(pos(*doc, "MAX_SIZE"), "\"q\" + "));
    REQUIRE(waiter.until_ready(h));
    CHECK(style_at(h, *doc, pos(*doc, "\"q\"")) == Style::kString);

    // Undo — тоже правка для разбора.
    REQUIRE(doc->undo());
    REQUIRE(waiter.until_ready(h));
    CHECK(style_at(h, *doc, pos(*doc, "MAX_SIZE")) == Style::kConstant);
}

TEST_CASE("syntax: styles for a sub-range and other languages") {
    Waiter waiter;
    SyntaxService service([&] { waiter.notify(); });
    auto doc = std::make_shared<Document>("def f(x):\n    return \"s\\n\"  # c\n", LineEnding::LF);
    Highlighter h(service, Languages::builtin().get("python"), doc);
    REQUIRE(waiter.until_ready(h));
    std::vector<StyleSpan> spans;
    const std::size_t line2 = doc->text().line_start(1);
    h.styles(doc->text(), line2, doc->text().size(), spans);
    REQUIRE_FALSE(spans.empty());
    for (const StyleSpan& s : spans) CHECK(s.start >= line2);  // только запрошенный диапазон
    CHECK(style_at(h, *doc, pos(*doc, "def")) == Style::kKeyword);
    CHECK(style_at(h, *doc, pos(*doc, "# c")) == Style::kComment);
    CHECK(style_at(h, *doc, pos(*doc, "\"s")) == Style::kString);
    CHECK(style_at(h, *doc, pos(*doc, "\\n")) == Style::kEscape);  // вложенное — поверх строки
    CHECK(style_at(h, *doc, pos(*doc, "f(")) == Style::kFunction);
}

TEST_CASE("syntax: closing a document mid-parse and rapid edits are safe") {
    Waiter waiter;
    SyntaxService service([&] { waiter.notify(); });
    std::string big;
    for (int i = 0; i < 20000; ++i) big += "int f" + std::to_string(i) + "(int a) { return a * 2; }\n";
    auto doc = std::make_shared<Document>(big, LineEnding::LF);
    const auto c = Languages::builtin().get("c");
    {
        Highlighter h(service, c, doc);  // разбор начался — и документ закрыли
    }
    Highlighter h(service, c, doc);
    for (int i = 0; i < 50; ++i) REQUIRE(doc->insert(0, "x"));  // правки во время разбора отменяют его
    REQUIRE(doc->erase(0, 50));
    REQUIRE(waiter.until_ready(h));
    CHECK(style_at(h, *doc, pos(*doc, "return")) == Style::kKeyword);
}

TEST_CASE("languages: comment markers reach runtime metadata without inventing JSON comments") {
    const auto& specs = Languages::builtin().specs(); REQUIRE(specs.size() == 10);
    for (const auto& spec : specs) {
        if (spec.id == "json" || spec.id == "markdown" || spec.id == "xml") CHECK(spec.line_comment.empty());
        else if (spec.id == "python" || spec.id == "bash" || spec.id == "make") CHECK(spec.line_comment == "#");
        else CHECK(spec.line_comment == "//");
    }
}

TEST_CASE("syntax: Makefiles and Markdown are detected without configuration") {
    auto& languages = Languages::builtin();
    for (const auto* path : {"Makefile", "makefile", "GNUmakefile", "MAKEFILE", "build.mk", "rules.MAK"}) CHECK(languages.detect(path, "") == "make");
    for (const auto* path : {"README.md", "notes.MARKDOWN", "doc.mdown"}) CHECK(languages.detect(path, "") == "markdown");
    CHECK(languages.detect("Makefile", "", {{"Makefile", "plain"}}) == std::nullopt);
    CHECK(languages.detect("notes.md", "", {{"*.md", "python"}}) == "python");
}
TEST_CASE("syntax: Makefile targets, variables, directives and recipe references") {
    Waiter waiter; SyntaxService service([&] { waiter.notify(); });
    auto doc = std::make_shared<Document>("# Build\nCC := gcc\nifeq ($(MODE),debug)\ninclude extra.mk\nendif\nall: main.o\n\t$(CC) $< -o $@\n", LineEnding::LF);
    Highlighter highlighter(service, Languages::builtin().get("make"), doc);
    REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, 0) == Style::kComment);
    CHECK(style_at(highlighter, *doc, pos(*doc, "CC")) == Style::kConstantBuiltin);
    CHECK(style_at(highlighter, *doc, pos(*doc, ":=")) == Style::kOperator);
    CHECK(style_at(highlighter, *doc, pos(*doc, "ifeq")) == Style::kKeyword);
    CHECK(style_at(highlighter, *doc, pos(*doc, "include")) == Style::kKeyword);
    CHECK(style_at(highlighter, *doc, pos(*doc, "all:")) == Style::kLabel);
    CHECK(style_at(highlighter, *doc, pos(*doc, "$<") + 1) == Style::kVariableBuiltin);
}
TEST_CASE("syntax: Markdown block, inline and fenced languages share snapshot coordinates") {
    Waiter waiter; SyntaxService service([&] { waiter.notify(); });
    const std::string source = "# Заголовок\n\nText **strong** and *emphasis* with `code`.\n\n```cpp\nint main() { return 42; }\n```\n\n```python\ndef example():\n    return True\n```\n\n```make\nall: dep\n\t$(CC) $<\n```\n";
    auto doc = std::make_shared<Document>(source, LineEnding::LF);
    Highlighter highlighter(service, Languages::builtin().get("markdown"), doc);
    REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, pos(*doc, "Заголовок")) == Style::kKeyword);
    CHECK(style_at(highlighter, *doc, pos(*doc, "strong")) == Style::kConstant);
    CHECK(style_at(highlighter, *doc, pos(*doc, "emphasis")) == Style::kString);
    CHECK(style_at(highlighter, *doc, pos(*doc, "code")) == Style::kEmbedded);
    CHECK(style_at(highlighter, *doc, pos(*doc, "return 42")) == Style::kKeyword);
    CHECK(style_at(highlighter, *doc, pos(*doc, "42")) == Style::kNumber);
    CHECK(style_at(highlighter, *doc, pos(*doc, "def example")) == Style::kKeyword);
    CHECK(style_at(highlighter, *doc, pos(*doc, "all: dep")) == Style::kLabel);
    REQUIRE(doc->insert(0, "Новая строка\n\n"));
    REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, pos(*doc, "return 42")) == Style::kKeyword);
    const auto fence = pos(*doc, "```cpp");
    REQUIRE(doc->replace(fence + 3, 3, "unknown"));
    REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, pos(*doc, "return 42")) == Style::kEmbedded);
    REQUIRE(doc->undo()); REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, pos(*doc, "return 42")) == Style::kKeyword);
}

TEST_CASE("syntax: completion batches inserting headers keep incremental colors equal to a fresh parse") {
    Waiter waiter; SyntaxService service([&] { waiter.notify(); });
    auto doc = std::make_shared<Document>("// Пример\nint main(void) {\n    pri;\n    return 42;\n}\n", LineEnding::LF);
    const auto language = Languages::builtin().get("c"); REQUIRE(language);
    Highlighter highlighter(service, language, doc); REQUIRE(waiter.until_ready(highlighter));
    const auto call = pos(*doc, "pri");
    const std::vector<TextEdit> completion{{0, 0, "#include <stdio.h>\n"}, {call, 3, "printf(\"value\")"}};
    REQUIRE(doc->apply(completion));
    CHECK(style_at(highlighter, *doc, pos(*doc, "return")) == Style::kKeyword);
    REQUIRE(waiter.until_ready(highlighter));
    const auto check = [&] {
        Highlighter fresh(service, language, doc); REQUIRE(waiter.until_ready(fresh));
        std::vector<StyleSpan> actual, expected;
        highlighter.styles(doc->text(), 0, doc->text().size(), actual);
        fresh.styles(doc->text(), 0, doc->text().size(), expected);
        CHECK(actual == expected);
        CHECK(style_at(highlighter, *doc, pos(*doc, "return")) == Style::kKeyword);
        CHECK(style_at(highlighter, *doc, pos(*doc, "42")) == Style::kNumber);
    };
    check();
    CHECK(style_at(highlighter, *doc, pos(*doc, "stdio.h")) == Style::kString);
    REQUIRE(doc->undo()); REQUIRE(waiter.until_ready(highlighter)); check();
    REQUIRE(doc->redo()); REQUIRE(waiter.until_ready(highlighter)); check();
    // История объединяет последовательные правки с разными направлениями смещений.
    doc->seal_undo_group();
    REQUIRE(doc->insert(0, "// first\n", {.group = 91}));
    REQUIRE(doc->replace(pos(*doc, "printf"), 6, "puts", {.group = 91}));
    REQUIRE(doc->insert(doc->text().size(), "// suffix\n", {.group = 91}));
    REQUIRE(waiter.until_ready(highlighter)); check();
    REQUIRE(doc->undo()); REQUIRE(waiter.until_ready(highlighter)); check();
    REQUIRE(doc->redo()); REQUIRE(waiter.until_ready(highlighter)); check();
}

TEST_CASE("syntax: Java and XML file types are available without configuration") {
    auto& languages = Languages::builtin();
    const auto java = languages.get("java"); REQUIRE(java); CHECK(java->spec().indentation == IndentSyntax::Java);
    const auto xml = languages.get("xml"); REQUIRE(xml); CHECK(xml->spec().indentation == IndentSyntax::Xml);
    CHECK(xml->spec().block_comment == BlockComment{"<!--", "-->"});
    for (const auto* path : {"Main.java", "module-info.java", "package-info.JAVA"}) CHECK(languages.detect(path, "") == "java");
    for (const auto* path : {"pom.xml", "build.XML", "schema.xsd", "style.xsl", "style.xslt", "schema.rng", "icon.svg", "page.xhtml", "view.fxml", "form.ui", "service.wsdl", "project.csproj", "project.fsproj", "project.vbproj", "project.vcxproj", "build.props", "build.targets", "strings.resx", "Info.plist"}) CHECK(languages.detect(path, "") == "xml");
    CHECK_FALSE(languages.detect("settings.config", ""));
    CHECK(languages.detect("Main.java", "", {{"*.java", "plain"}}) == std::nullopt);
    CHECK(languages.detect("pom.xml", "", {{"*.xml", "json"}}) == "json");
    CHECK(languages.detect("index.html", "") == std::nullopt);
}
TEST_CASE("syntax: Java records, annotations, literals and Unicode survive incremental edits") {
    Waiter waiter; SyntaxService service([&] { waiter.notify(); });
    const std::string source = "package demo;\nimport java.util.List;\n// Пример\n@Deprecated\npublic record Point(int x, int y) {\n"
        "  static final int LIMIT = 0b1010;\n  String value() { return \"Привет\\n\"; }\n"
        "  String block() { return \"\"\"\n<note/>\n\"\"\"; }\n}\n";
    auto doc = std::make_shared<Document>(source, LineEnding::LF);
    const auto language = Languages::builtin().get("java"); REQUIRE(language);
    Highlighter highlighter(service, language, doc); REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, pos(*doc, "package")) == Style::kKeyword);
    CHECK(style_at(highlighter, *doc, pos(*doc, "Пример")) == Style::kComment);
    CHECK(style_at(highlighter, *doc, pos(*doc, "Deprecated")) == Style::kAttribute);
    CHECK(style_at(highlighter, *doc, pos(*doc, "Point")) == Style::kType);
    CHECK(style_at(highlighter, *doc, pos(*doc, "int x")) == Style::kTypeBuiltin);
    CHECK(style_at(highlighter, *doc, pos(*doc, "LIMIT")) == Style::kConstant);
    CHECK(style_at(highlighter, *doc, pos(*doc, "0b1010")) == Style::kNumber);
    CHECK(style_at(highlighter, *doc, pos(*doc, "value()")) == Style::kFunction);
    CHECK(style_at(highlighter, *doc, pos(*doc, "Привет")) == Style::kString);
    CHECK(style_at(highlighter, *doc, pos(*doc, "\\n")) == Style::kEscape);
    CHECK(style_at(highlighter, *doc, pos(*doc, "<note/>")) == Style::kString);
    const auto verify = [&] {
        REQUIRE(waiter.until_ready(highlighter));
        Highlighter fresh(service, language, doc); REQUIRE(waiter.until_ready(fresh));
        std::vector<StyleSpan> actual, expected;
        highlighter.styles(doc->text(), 0, doc->text().size(), actual);
        fresh.styles(doc->text(), 0, doc->text().size(), expected);
        CHECK(actual == expected);
    };
    const std::vector<TextEdit> edits{{0, 0, "// Added\n"}, {pos(*doc, "0b1010"), 6, "4242"}};
    REQUIRE(doc->apply(edits)); verify();
    CHECK(style_at(highlighter, *doc, pos(*doc, "4242")) == Style::kNumber);
    REQUIRE(doc->undo()); verify(); REQUIRE(doc->redo()); verify();
}
TEST_CASE("syntax: XML namespaces, declarations, entities and CDATA stay correct after batched edits") {
    Waiter waiter; SyntaxService service([&] { waiter.notify(); });
    const std::string source = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE root [<!ELEMENT root ANY><!ENTITY example \"value\">]>\n"
        "<!-- Комментарий -->\n<?xml-stylesheet type=\"text/xsl\" href=\"style.xsl\"?>\n"
        "<root xmlns:p=\"urn:demo\" name=\"значение\">\n<p:child id=\"x\"/> &amp; &#x41; &example;\n"
        "<![CDATA[<raw> & unchanged]]>\n</root>\n";
    auto doc = std::make_shared<Document>(source, LineEnding::LF);
    const auto language = Languages::builtin().get("xml"); REQUIRE(language);
    Highlighter highlighter(service, language, doc); REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, pos(*doc, "1.0")) == Style::kNumber);
    CHECK(style_at(highlighter, *doc, pos(*doc, "UTF-8")) == Style::kString);
    CHECK(style_at(highlighter, *doc, pos(*doc, "DOCTYPE")) == Style::kKeyword);
    CHECK(style_at(highlighter, *doc, pos(*doc, "Комментарий")) == Style::kComment);
    CHECK(style_at(highlighter, *doc, pos(*doc, "p:child")) == Style::kTag);
    CHECK(style_at(highlighter, *doc, pos(*doc, "xmlns:p")) == Style::kProperty);
    CHECK(style_at(highlighter, *doc, pos(*doc, "значение")) == Style::kString);
    CHECK(style_at(highlighter, *doc, pos(*doc, "&amp;")) == Style::kConstantBuiltin);
    CHECK(style_at(highlighter, *doc, pos(*doc, "&#x41;")) == Style::kConstant);
    CHECK(style_at(highlighter, *doc, pos(*doc, "<raw>")) == Style::kEmbedded);
    const auto verify = [&] {
        REQUIRE(waiter.until_ready(highlighter));
        Highlighter fresh(service, language, doc); REQUIRE(waiter.until_ready(fresh));
        std::vector<StyleSpan> actual, expected;
        highlighter.styles(doc->text(), 0, doc->text().size(), actual);
        fresh.styles(doc->text(), 0, doc->text().size(), expected);
        CHECK(actual == expected);
    };
    const auto first = pos(*doc, "<root ") + 1;
    const auto last = pos(*doc, "</root>") + 2;
    const std::vector<TextEdit> edits{{first, 4, "document"}, {last, 4, "document"}};
    REQUIRE(doc->apply(edits)); verify();
    CHECK(style_at(highlighter, *doc, pos(*doc, "document xmlns")) == Style::kTag);
    REQUIRE(doc->undo()); verify(); REQUIRE(doc->redo()); verify();
}
TEST_CASE("syntax: Markdown fences highlight Java, XML and XML aliases") {
    Waiter waiter; SyntaxService service([&] { waiter.notify(); });
    auto doc = std::make_shared<Document>("```java\npublic record Point(int x) {}\n```\n\n"
        "```xml\n<root value=\"текст\"/>\n```\n\n```svg\n<svg width=\"42\"/>\n```\n", LineEnding::LF);
    Highlighter highlighter(service, Languages::builtin().get("markdown"), doc); REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, pos(*doc, "public")) == Style::kKeyword);
    CHECK(style_at(highlighter, *doc, pos(*doc, "Point")) == Style::kType);
    CHECK(style_at(highlighter, *doc, pos(*doc, "root value")) == Style::kTag);
    CHECK(style_at(highlighter, *doc, pos(*doc, "текст")) == Style::kString);
    CHECK(style_at(highlighter, *doc, pos(*doc, "svg width")) == Style::kTag);
}

TEST_CASE("syntax: rapid consecutive edits publish consistent snapshots to the worker") {
    Waiter waiter; SyntaxService service([&] { waiter.notify(); });
    auto doc = std::make_shared<Document>("int main(void) { return 42; }\n");
    const auto language = Languages::builtin().get("c"); REQUIRE(language);
    Highlighter highlighter(service, language, doc); REQUIRE(waiter.until_ready(highlighter));
    for (int round = 0; round < 150; ++round) {
        INFO(round);
        REQUIRE(doc->insert(0, "// prefix\n"));
        REQUIRE(doc->replace(pos(*doc, "42"), 2, "123"));
        REQUIRE(doc->erase(0, 10));
        REQUIRE(doc->replace(pos(*doc, "123"), 3, "42"));
        REQUIRE(waiter.until_ready(highlighter));
        Highlighter fresh(service, language, doc); REQUIRE(waiter.until_ready(fresh));
        std::vector<StyleSpan> actual, expected;
        highlighter.styles(doc->text(), 0, doc->text().size(), actual);
        fresh.styles(doc->text(), 0, doc->text().size(), expected);
        CHECK(actual == expected);
    }
}
