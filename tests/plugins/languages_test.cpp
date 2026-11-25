// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include <fstream>
#include "plugins/language_service.hpp"
#include "lsp/servers.hpp"
#include "syntax/highlighter.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
namespace {
constexpr auto kLanguage = R"JSON({"schema_version":1,"id":"demo.language","name":"Demo Language","languages":[{
    "id":"demo","name":"Demo","scope":"source.demo","line_comment":";;","block_comment":["(*","*)"],"indentation":"java","extensions":["demo"],"filenames":["Demofile"],
    "interpreters":["demo"],"grammar":"builtin/python","highlights":["builtin/python","queries/highlights.scm"],"symbols":["builtin/python/symbols"]}],
    "language_servers":[{"name":"demo-server","languages":["demo"],"command":["demo-lsp","--stdio"],"language_ids":{"demo":"python"}}]})JSON";
void file(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path()); std::ofstream(path, std::ios::binary) << text;
}
std::shared_ptr<const plugins::Catalog> catalog(const std::filesystem::path& directory, std::string_view source = kLanguage) {
    file(directory / "owner/plugin.json", R"({"api_version":1,"id":"owner","name":"Owner",
        "contributes":{"language_packages":[{"id":"demo","name":"Demo","path":"language/package.json"}]}})");
    file(directory / "owner/language/package.json", source);
    file(directory / "owner/language/queries/highlights.scm", "(identifier) @constant");
    return std::make_shared<const plugins::Catalog>(plugins::discover(directory, {}));
}
}
TEST_CASE("plugin languages: precompiled snapshots share detection, metadata and LSP") {
    const test::TempDir dir; const auto owner = catalog(dir.path());
    const auto prepared = plugins::prepare_languages(*owner); REQUIRE(prepared);
    CHECK((*prepared)->diagnostics.empty());
    CHECK((*prepared)->languages->detect("file.demo", "") == "demo");
    CHECK((*prepared)->languages->detect("Demofile", "") == "demo");
    CHECK((*prepared)->languages->detect("script", "#!/usr/bin/env demo") == "demo");
    CHECK((*prepared)->languages->detect("file.txt", "", {{"*.txt", "demo"}}) == "demo");
    const auto language = (*prepared)->get("demo"); REQUIRE(language); REQUIRE(language->query());
    CHECK(language->spec().scope == "source.demo");
    CHECK(language->spec().line_comment == ";;");
    CHECK(language->spec().block_comment == BlockComment{"(*", "*)"});
    CHECK(language->spec().indentation == IndentSyntax::Java);
    CHECK(language->symbol_query());
    CHECK(language == (*prepared)->get("demo"));
    CHECK((*prepared)->get("python") == syntax::Languages::builtin().get("python"));
    std::vector<std::string> diagnostics;
    const auto servers = lsp::configured_servers((*prepared)->registry, json::Object{}, diagnostics);
    const auto* server = lsp::server_for(servers, "demo"); REQUIRE(server);
    CHECK(lsp::lsp_language_id(*server, "demo") == "python");
    CHECK(server->command == std::vector<std::string>{"demo-lsp", "--stdio"});
}
TEST_CASE("plugin languages: broken updates retain a valid package but disabled owners are removed") {
    const test::TempDir dir; const auto owner = catalog(dir.path());
    auto first = plugins::prepare_languages(*owner); REQUIRE(first);
    const auto held = (*first)->get("demo"); REQUIRE(held);
    file(dir.path() / "owner/language/queries/highlights.scm", "(invalid_python_node) @constant");
    const auto second = plugins::prepare_languages(*owner, *first); REQUIRE(second);
    CHECK_FALSE((*second)->diagnostics.empty());
    CHECK((*second)->get("demo") == held);
    std::string conflicting(kLanguage);
    conflicting.replace(conflicting.find("demo.language"), std::string_view("demo.language").size(), "b3ed.python");
    const auto conflict_owner = catalog(dir.path(), conflicting);
    const auto conflict = plugins::prepare_languages(*conflict_owner, *first); REQUIRE(conflict);
    CHECK((*conflict)->get("demo") == held); CHECK_FALSE((*conflict)->diagnostics.empty());
    const auto removed = plugins::discover(dir.path(), {"owner"});
    const auto third = plugins::prepare_languages(removed, *second); REQUIRE(third);
    CHECK_FALSE((*third)->registry.language("demo"));
    CHECK_FALSE((*third)->get("demo"));
    first = Error{0, "released"};
    REQUIRE(held->query()); CHECK(held->spec().highlight_queries.back() == "(identifier) @constant");
}
TEST_CASE("plugin languages: native factories, unknown grammars and builtin id conflicts are rejected") {
    const test::TempDir dir;
    for (const auto& replacement : {std::pair{"builtin/python", "parser.so"}, std::pair{"builtin/python", "builtin/missing"},
                                    std::pair{"\"demo\"", "\"python\""}}) {
        std::string source(kLanguage);
        std::size_t position = 0;
        while ((position = source.find(replacement.first, position)) != std::string::npos) {
            source.replace(position, std::string_view(replacement.first).size(), replacement.second);
            position += std::string_view(replacement.second).size();
        }
        REQUIRE(packages::parse_manifest(source));
        const auto owner = catalog(dir.path(), source);
        const auto prepared = plugins::prepare_languages(*owner); REQUIRE(prepared);
        CHECK_FALSE((*prepared)->diagnostics.empty());
        CHECK_FALSE((*prepared)->registry.package("demo.language"));
    }
}
TEST_CASE("plugin languages: query reads reject oversized and escaping resources") {
    const test::TempDir dir; const auto owner = catalog(dir.path());
    const auto query = dir.path() / "owner/language/queries/highlights.scm";
    file(query, std::string(256 * 1024 + 1, ' '));
    const auto large = plugins::prepare_languages(*owner); REQUIRE(large);
    CHECK_FALSE((*large)->registry.language("demo"));
    file(dir.path() / "outside.scm", "(identifier) @constant");
    std::filesystem::remove(query);
    std::error_code error; std::filesystem::create_symlink(dir.path() / "outside.scm", query, error);
    if (!error) {
        const auto escaped = plugins::prepare_languages(*owner); REQUIRE(escaped);
        CHECK_FALSE((*escaped)->registry.language("demo")); CHECK_FALSE((*escaped)->diagnostics.empty());
    }
}
TEST_CASE("plugin languages: malformed manifests do not hide independent valid packages") {
    const test::TempDir dir; const auto owner = catalog(dir.path());
    file(dir.path() / "bad/plugin.json", R"({"api_version":1,"id":"bad","name":"Bad",
        "contributes":{"language_packages":[{"id":"bad","name":"Bad","path":"package.json"}]}})");
    file(dir.path() / "bad/package.json", R"({"schema_version":999})");
    const auto prepared = plugins::prepare_languages(plugins::discover(dir.path(), {})); REQUIRE(prepared);
    CHECK((*prepared)->registry.language("demo")); CHECK_FALSE((*prepared)->diagnostics.empty());
    CHECK_FALSE(plugins::prepare_languages(*owner, {}, [] { return true; }));
}
TEST_CASE("plugin languages: service publishes only the newest owner snapshot") {
    const test::TempDir dir; const auto owner = catalog(dir.path());
    std::mutex mutex; std::condition_variable condition;
    plugins::LanguageService service([&] { const std::scoped_lock lock(mutex); condition.notify_all(); });
    for (int i = 0; i < 20; ++i) service.submit(owner, {});
    const auto empty = std::make_shared<const plugins::Catalog>();
    service.submit(empty, {});
    std::optional<plugins::LanguageService::Ready> ready;
    std::unique_lock lock(mutex);
    condition.wait_for(lock, std::chrono::seconds(5), [&] { ready = service.take(); return ready.has_value(); });
    REQUIRE(ready); CHECK(ready->owner == empty); REQUIRE(ready->catalog);
    CHECK_FALSE((*ready->catalog)->registry.language("demo"));
}
TEST_CASE("plugin languages: painting bounds captures and keeps a language alive after unload") {
    const test::TempDir dir; const auto owner = catalog(dir.path());
    auto prepared = plugins::prepare_languages(*owner); REQUIRE(prepared);
    const auto language = (*prepared)->get("demo"); REQUIRE(language);
    prepared = Error{0, "unloaded"};
    std::string text;
    for (int i = 0; i < 20000; ++i) text += "name = 1\n";
    auto document = std::make_shared<Document>(std::move(text));
    syntax::SyntaxService service([] {});
    syntax::Highlighter highlighter(service, language, document);
    REQUIRE(highlighter.wait_ready(std::chrono::seconds(10)));
    std::vector<StyleSpan> spans;
    highlighter.styles(document->snapshot(), 0, 8, spans);
    REQUIRE_FALSE(spans.empty()); CHECK(spans.front().style == Style::kConstant);
    highlighter.styles(document->snapshot(), 0, document->text().size(), spans);
    CHECK(spans.size() <= 8192);
    highlighter.styles(document->snapshot(), 0, 8, spans);  // ограниченный проход не портит следующий
    REQUIRE_FALSE(spans.empty()); CHECK(spans.front().style == Style::kConstant);
}

TEST_CASE("plugin languages: invalid symbol queries retain the previous valid package") {
    const test::TempDir dir; const auto owner = catalog(dir.path());
    const auto first = plugins::prepare_languages(*owner); REQUIRE(first);
    const auto held = (*first)->get("demo"); REQUIRE(held); REQUIRE(held->symbol_query());
    std::string source(kLanguage); source.replace(source.find("builtin/python/symbols"), std::string_view("builtin/python/symbols").size(), "queries/symbols.scm");
    const auto changed = catalog(dir.path(), source);
    file(dir.path() / "owner/language/queries/symbols.scm", "(identifier) @name");
    const auto invalid = plugins::prepare_languages(*changed, *first); REQUIRE(invalid);
    CHECK_FALSE((*invalid)->diagnostics.empty()); CHECK((*invalid)->get("demo") == held);
    file(dir.path() / "owner/language/queries/symbols.scm", "(function_definition name: (identifier) @name) @symbol.function");
    const auto fixed = plugins::prepare_languages(*changed, *invalid); REQUIRE(fixed);
    CHECK((*fixed)->diagnostics.empty()); const auto ready = (*fixed)->get("demo"); REQUIRE(ready); CHECK(ready->symbol_query()); CHECK(ready != held);
}
