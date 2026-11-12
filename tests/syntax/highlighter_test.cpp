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
    CHECK_FALSE(Languages::create(packages::builtin_registry(), resources));
    packages::Registry registry;
    json::Array definitions;
    for (int index = 0; index < 17; ++index) {
        json::Object definition;
        definition.set("id", "language" + std::to_string(index));
        definition.set("name", "Language");
        definition.set("scope", "source.demo");
        definition.set("grammar", "c");
        definition.set("highlights", json::Array{"q"});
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
    CHECK(l.detect("tool", "#!/usr/bin/env -S node --flag") == "javascript");
    CHECK(l.detect("run", "#!/bin/bash -e") == "bash");
    CHECK_FALSE(l.detect("README", "hello"));
    CHECK(l.detect("x.h", "", {{"*.h", "cpp"}}) == "cpp");    // ассоциация пользователя
    CHECK_FALSE(l.detect("x.c", "", {{"*.c", "plain"}}));     // явное «без подсветки»
}

TEST_CASE("syntax: TypeScript file families and TSX use separate grammars") {
    const auto& languages = Languages::builtin();
    for (const auto path : {"main.ts", "module.mts", "module.cts", "types.d.ts", "types.d.mts", "SRC/MAIN.TS"})
        CHECK(languages.detect(path, "") == "typescript");
    CHECK(languages.detect("view.tsx", "") == "tsx");
    CHECK(languages.detect("VIEW.TSX", "") == "tsx");
    CHECK(languages.detect("view.jsx", "") == "javascript");
    CHECK(languages.detect("view.tsx", "", {{"*.tsx", "typescript"}}) == "typescript");
    CHECK_FALSE(languages.detect("main.ts", "", {{"*.ts", "plain"}}));
    const auto ts = Languages::builtin().get("typescript");
    const auto tsx = Languages::builtin().get("tsx");
    REQUIRE(ts);
    REQUIRE(tsx);
    CHECK(ts->grammar() != tsx->grammar());
    CHECK(ts->spec().scope == "source.ts");
    CHECK(tsx->spec().scope == "source.tsx");
}

TEST_CASE("syntax: TypeScript types, parameters and incremental edits") {
    Waiter waiter;
    SyntaxService service([&] { waiter.notify(); });
    auto doc = std::make_shared<Document>(
        "interface Person { readonly name: string; }\n"
        "type Maybe<T> = T | undefined;\n"
        "function greet(person: Person, suffix?: string): string {\n"
        "  return person.name + \"hello\"; // greeting\n"
        "}\nconst count = <number>input;\n"
        "const config = {name: \"Ada\"} satisfies Person;\n", LineEnding::LF);
    auto language = Languages::builtin().get("typescript");
    REQUIRE(language);
    Highlighter highlighter(service, language, doc);
    REQUIRE(waiter.until_ready(highlighter));
    for (const auto token : {"interface", "readonly", "type", "return", "satisfies"})
        CHECK(style_at(highlighter, *doc, pos(*doc, token)) == Style::kKeyword);
    CHECK(style_at(highlighter, *doc, pos(*doc, "Person")) == Style::kType);
    CHECK(style_at(highlighter, *doc, pos(*doc, "string")) == Style::kTypeBuiltin);
    CHECK(style_at(highlighter, *doc, pos(*doc, "<number>") + 1) == Style::kTypeBuiltin);
    CHECK(style_at(highlighter, *doc, pos(*doc, "greet")) == Style::kFunction);
    CHECK(style_at(highlighter, *doc, pos(*doc, "person:")) == Style::kParameter);
    CHECK(style_at(highlighter, *doc, pos(*doc, "suffix?")) == Style::kParameter);
    CHECK(style_at(highlighter, *doc, pos(*doc, "\"hello\"")) == Style::kString);
    CHECK(style_at(highlighter, *doc, pos(*doc, "// greeting")) == Style::kComment);

    const auto start = pos(*doc, "<number>");
    REQUIRE(doc->erase(start, 8));
    REQUIRE(doc->insert(start, "\"edited\" + "));
    REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, start) == Style::kString);
    REQUIRE(doc->undo());
    REQUIRE(doc->undo());
    REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, start + 1) == Style::kTypeBuiltin);
}

TEST_CASE("syntax: TSX combines JSX markup, expressions and type annotations") {
    Waiter waiter;
    SyntaxService service([&] { waiter.notify(); });
    auto doc = std::make_shared<Document>(
        "interface Props { title: string; }\n"
        "const View = (props: Props) => <section className=\"card\">\n"
        "  <span>{props.title + 42}</span><input disabled />\n"
        "</section>;\n", LineEnding::LF);
    auto language = Languages::builtin().get("tsx");
    REQUIRE(language);
    Highlighter highlighter(service, language, doc);
    REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, pos(*doc, "interface")) == Style::kKeyword);
    CHECK(style_at(highlighter, *doc, pos(*doc, "Props")) == Style::kType);
    CHECK(style_at(highlighter, *doc, pos(*doc, "string")) == Style::kTypeBuiltin);
    CHECK(style_at(highlighter, *doc, pos(*doc, "props:")) == Style::kParameter);
    for (const auto token : {"section", "span", "input"})
        CHECK(style_at(highlighter, *doc, pos(*doc, token)) == Style::kTag);
    for (const auto token : {"className", "disabled"})
        CHECK(style_at(highlighter, *doc, pos(*doc, token)) == Style::kAttribute);
    CHECK(style_at(highlighter, *doc, pos(*doc, "\"card\"")) == Style::kString);
    CHECK(style_at(highlighter, *doc, pos(*doc, "42")) == Style::kNumber);
    REQUIRE(doc->insert(pos(*doc, "42"), "7 + "));
    REQUIRE(waiter.until_ready(highlighter));
    CHECK(style_at(highlighter, *doc, pos(*doc, "7 + ")) == Style::kNumber);
    CHECK(style_at(highlighter, *doc, pos(*doc, "</section>") + 2) == Style::kTag);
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
        if (spec.id == "json") CHECK(spec.line_comment.empty());
        else if (spec.id == "python" || spec.id == "bash") CHECK(spec.line_comment == "#");
        else CHECK(spec.line_comment == "//");
    }
}
