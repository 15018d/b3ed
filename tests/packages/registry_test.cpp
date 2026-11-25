// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <functional>

#include "packages/registry.hpp"
#include "lsp/servers.hpp"

using namespace b3ed;
using namespace b3ed::packages;

namespace {
constexpr std::string_view kManifest = R"({
    "schema_version":1,"id":"test.language","name":"Test language",
    "languages":[{"id":"demo","name":"Demo","scope":"source.demo","grammar":"parser",
        "extensions":["demo"],"highlights":["queries/base.scm","queries/demo.scm"]}],
    "language_servers":[{"name":"demo-server","languages":["demo"],
        "command":["demo-lsp","--option","same","--other","same",""],"root_markers":[".git"],
        "language_ids":{"demo":"demo-lsp"},"initialization_options":{"nested":{"enabled":true}}}]
})";
std::string change_manifest(const std::function<void(json::Object&)>& edit) {
    auto value = json::parse(kManifest);
    REQUIRE(value);
    REQUIRE(value->as_object());
    edit(*value->as_object());
    return json::write(*value);
}
}

TEST_CASE("packages: manifests own data and preserve resource order, argv and opaque options") {
    auto source = std::string(kManifest);
    const auto manifest = parse_manifest("// JSONC\n" + source);
    REQUIRE(manifest);
    source.assign(source.size(), '?');
    CHECK(manifest->id == "test.language");
    REQUIRE(manifest->languages.size() == 1);
    CHECK(manifest->languages[0].highlights == std::vector<std::string>{"queries/base.scm", "queries/demo.scm"});
    CHECK(manifest->language_servers[0].command == std::vector<std::string>{"demo-lsp", "--option", "same", "--other", "same", ""});
    CHECK(manifest->language_servers[0].language_ids == std::vector<std::pair<std::string, std::string>>{{"demo", "demo-lsp"}});
    CHECK(manifest->language_servers[0].initialization_options.find("nested")->find("enabled")->as_bool() == true);
    Registry registry;
    REQUIRE(registry.add(kManifest));
    const auto options = json::parse(R"({"demo-server":{"command":["custom-server"]}})");
    REQUIRE(options);
    std::vector<std::string> diagnostics;
    const auto servers = lsp::configured_servers(registry, *options, diagnostics);
    CHECK(diagnostics.empty());
    REQUIRE(servers.size() == 1);
    CHECK(servers[0].command == std::vector<std::string>{"custom-server"});
    CHECK(lsp::lsp_language_id(servers[0], "demo") == "demo-lsp");
}
TEST_CASE("packages: manifest version, shape, UTF-8 and size are checked") {
    for (const auto text : {"{", "[]", "{}", R"({"schema_version":2})", R"({"schema_version":1.0})"})
        CHECK_FALSE(parse_manifest(text));
    CHECK_FALSE(parse_manifest(change_manifest([](auto& root) { root.set("unknown", true); })));
    CHECK_FALSE(parse_manifest(change_manifest([](auto& root) { root.set("id", "../escape"); })));
    CHECK_FALSE(parse_manifest(change_manifest([](auto& root) { root.set("name", "bad\nname"); })));
    CHECK_FALSE(parse_manifest(std::string(256 * 1024 + 1, ' ')));
    CHECK_FALSE(parse_manifest(std::string("{\"id\":\"\xFF\"}")));
}
TEST_CASE("packages: language definitions reject typos, aliases and reserved ids") {
    for (const auto definition : {
        R"({"id":"plain"})", R"({"id":"Demo"})", R"({"scope":"bad scope"})",
        R"({"extensions":[".demo"]})", R"({"extensions":["DEMO"]})", R"({"extensions":["demo","demo"]})",
        R"({"filenames":["dir/file"]})", R"({"interpreters":["../tool"]})",
        R"({"highlights":[]})", R"({"highlights":[false]})", R"({"typo":"x"})"}) {
        const auto text = change_manifest([&](auto& root) {
            auto* first = (*root.find("languages")->as_array())[0].as_object();
            const auto override = json::parse(definition);
            REQUIRE(override);
            for (const auto& [key, value] : *override->as_object()) first->set(key, value);
        });
        CHECK_FALSE(parse_manifest(text));
    }
    CHECK_FALSE(parse_manifest(change_manifest([](auto& root) {
        auto* list = root.find("languages")->as_array();
        const auto duplicate = (*list)[0];
        list->push_back(duplicate);
    })));
}
TEST_CASE("packages: resource names are portable relative names without traversal") {
    for (const auto path : {"", "/absolute", "C:/absolute", "a\\b", "../query", "a/../query", "./query", "a//b", "a/", "a/\n"}) {
        CAPTURE(path);
        CHECK_FALSE(parse_manifest(change_manifest([&](auto& root) {
            (*root.find("languages")->as_array())[0].as_object()->set("grammar", path);
        })));
        CHECK_FALSE(parse_manifest(change_manifest([&](auto& root) {
            (*root.find("languages")->as_array())[0].as_object()->set("highlights", json::Array{path});
        })));
    }
}
TEST_CASE("packages: language servers must reference local languages and valid protocol ids") {
    for (const auto definition : {R"({"languages":["unknown"]})", R"({"command":[]})", R"({"command":[""]})", R"({"command":["x",false]})",
        R"({"command":["x","a\u0000b"]})", R"({"root_markers":["../root"]})",
        R"({"language_ids":{"other":"other"}})", R"({"language_ids":{"demo":false}})", R"({"unknown":true})"}) {
        const auto text = change_manifest([&](auto& root) {
            auto* first = (*root.find("language_servers")->as_array())[0].as_object();
            const auto override = json::parse(definition);
            REQUIRE(override);
            for (const auto& [key, value] : *override->as_object()) first->set(key, value);
        });
        CHECK_FALSE(parse_manifest(text));
    }
}
TEST_CASE("packages: registration rejects conflicts without publishing a partial package") {
    Registry registry;
    REQUIRE(registry.add(kManifest));
    const auto* original = registry.language("demo");
    REQUIRE(original);
    CHECK_FALSE(registry.add(kManifest));
    const auto conflicting_language = change_manifest([](auto& root) { root.set("id", "another.package"); });
    CHECK_FALSE(registry.add(conflicting_language));
    const auto conflicting_server = change_manifest([](auto& root) {
        root.set("id", "another.package");
        (*root.find("languages")->as_array())[0].as_object()->set("id", "another");
        auto* server = (*root.find("language_servers")->as_array())[0].as_object();
        server->set("languages", json::Array{"another"});
        server->erase("language_ids");
    });
    CHECK_FALSE(registry.add(conflicting_server));
    CHECK_FALSE(registry.language("another"));
    CHECK_FALSE(registry.package("another.package"));
    CHECK(registry.language("demo") == original);
    CHECK(registry.packages().size() == 1);
}
TEST_CASE("packages: immutable snapshots keep metadata alive when a builder changes") {
    Registry registry;
    REQUIRE(registry.add(kManifest));
    const Registry snapshot = registry;
    const auto* original = snapshot.language("demo");
    const auto second = change_manifest([](auto& root) {
        root.set("id", "another.package");
        (*root.find("languages")->as_array())[0].as_object()->set("id", "another");
        root.erase("language_servers");
    });
    REQUIRE(registry.add(second));
    CHECK(registry.language("another"));
    CHECK_FALSE(snapshot.language("another"));
    CHECK(registry.language("demo") == original);
    registry = Registry{};
    REQUIRE(original);
    CHECK(original->name == "Demo");
    CHECK(snapshot.packages().size() == 1);
}
TEST_CASE("packages: registry package limit rejects the whole addition") {
    Registry registry;
    for (int index = 0; index < 64; ++index) {
        const auto text = change_manifest([&](auto& root) {
            root.set("id", "package" + std::to_string(index));
            (*root.find("languages")->as_array())[0].as_object()->set("id", "language" + std::to_string(index));
            root.erase("language_servers");
        });
        REQUIRE(registry.add(text));
    }
    CHECK(registry.packages().size() == 64);
    CHECK_FALSE(registry.add(kManifest));
    CHECK_FALSE(registry.language("demo"));
}
TEST_CASE("packages: built-in syntax and LSP metadata share one registry") {
    const auto& registry = builtin_registry();
    CHECK(registry.packages().size() == 9);
    REQUIRE(registry.package("b3ed.c-cpp"));
    CHECK(registry.package("b3ed.c-cpp")->languages.size() == 2);
    REQUIRE(registry.language("cpp"));
    CHECK(registry.language("cpp")->scope == "source.c++");
    CHECK_FALSE(registry.package("b3ed.rust"));
    CHECK_FALSE(registry.package("b3ed.typescript"));
    for (const auto language : {"rust", "javascript", "typescript", "tsx"}) {
        CHECK_FALSE(registry.language(language));
        CHECK_FALSE(lsp::server_for(lsp::builtin_servers(), language));
    }
    for (const auto& server : lsp::builtin_servers()) {
        const auto* description = registry.server(server.name);
        REQUIRE(description);
        CHECK(server.command == description->command);
        CHECK(server.languages == description->languages);
        CHECK(server.language_ids == description->language_ids);
    }
    // Пользовательские пересечения languages сохраняют прежний порядок выбора сервера.
    const auto config = json::parse(R"({"pyright":{"languages":["python","go"]}})");
    REQUIRE(config);
    std::vector<std::string> diagnostics;
    const auto servers = lsp::configured_servers(*config, diagnostics);
    REQUIRE(lsp::server_for(servers, "go"));
    CHECK(lsp::server_for(servers, "go")->name == "pyright");
}

TEST_CASE("packages: aggregate language, server and source limits are transactional") {
    for (const bool servers : {false, true}) {
        Registry registry;
        for (int package = 0; package < 9; ++package) {
            const auto text = change_manifest([&](auto& root) {
                root.set("id", "package" + std::to_string(package));
                const auto definition = (*root.find("languages")->as_array())[0];
                json::Array languages;
                for (int index = 0; index < (servers ? 1 : 32); ++index) {
                    auto item = definition;
                    item.as_object()->set("id", "language" + std::to_string(package) + "x" + std::to_string(index));
                    languages.push_back(std::move(item));
                }
                root.set("languages", languages);
                root.erase("language_servers");
                if (servers) {
                    json::Array entries;
                    for (int index = 0; index < 16; ++index) {
                        json::Object entry;
                        entry.set("name", "server" + std::to_string(package) + "x" + std::to_string(index));
                        entry.set("languages", json::Array{*languages[0].find("id")});
                        entry.set("command", json::Array{"test-server"});
                        entries.emplace_back(std::move(entry));
                    }
                    root.set("language_servers", std::move(entries));
                }
            });
            if (package < 8) REQUIRE(registry.add(text));
            else CHECK_FALSE(registry.add(text));
        }
        CHECK(registry.packages().size() == 8);
        CHECK_FALSE(registry.package("package8"));
    }
    Registry registry;
    for (int index = 0; index < 17; ++index) {
        auto text = change_manifest([&](auto& root) {
            root.set("id", "package" + std::to_string(index));
            (*root.find("languages")->as_array())[0].as_object()->set("id", "language" + std::to_string(index));
            root.erase("language_servers");
        });
        text.resize(256 * 1024, ' ');
        if (index < 16) REQUIRE(registry.add(text));
        else CHECK_FALSE(registry.add(text));
    }
    CHECK(registry.packages().size() == 16);
}
TEST_CASE("packages: optional line comment tokens are bounded data and reject invalid shapes") {
    const auto absent = parse_manifest(kManifest); REQUIRE(absent); CHECK(absent->languages[0].line_comment.empty());
    for (const auto prefix : {"//", "#", ";;", "λ", ""}) {
        const auto text = change_manifest([&](auto& root) { (*root.find("languages")->as_array())[0].as_object()->set("line_comment", prefix); });
        const auto manifest = parse_manifest(text); REQUIRE(manifest); CHECK(manifest->languages[0].line_comment == prefix);
    }
    for (const auto& prefix : {json::Value(false), json::Value(json::Array{}), json::Value("// "), json::Value("\n#"),
                               json::Value("a\tb"), json::Value(std::string(33, '/'))}) {
        CHECK_FALSE(parse_manifest(change_manifest([&](auto& root) { (*root.find("languages")->as_array())[0].as_object()->set("line_comment", prefix); })));
    }
}

TEST_CASE("packages: indentation modes are optional validated language data") {
    const auto plain = parse_manifest(kManifest); REQUIRE(plain);
    CHECK(plain->languages[0].indentation == IndentSyntax::None);
    for (const auto& [name, mode] : std::array{std::pair{"none", IndentSyntax::None},
                                              std::pair{"c_cpp", IndentSyntax::Cpp},
                                              std::pair{"python", IndentSyntax::Python},
                                              std::pair{"markdown", IndentSyntax::Markdown},
                                              std::pair{"java", IndentSyntax::Java},
                                              std::pair{"xml", IndentSyntax::Xml}}) {
        const auto parsed = parse_manifest(change_manifest([&](auto& root) {
            (*root.find("languages")->as_array())[0].as_object()->set("indentation", name);
        }));
        REQUIRE(parsed); CHECK(parsed->languages[0].indentation == mode);
    }
    for (const auto& value : {json::Value(true), json::Value(nullptr), json::Value("cpp"),
                              json::Value("Python"), json::Value(json::Object{})})
        CHECK_FALSE(parse_manifest(change_manifest([&](auto& root) {
            (*root.find("languages")->as_array())[0].as_object()->set("indentation", value);
        })));
}

TEST_CASE("packages: block comment delimiters are validated optional language data") {
    const auto plain = parse_manifest(kManifest); REQUIRE(plain); CHECK(plain->languages[0].block_comment.opening.empty());
    const auto field = [&](json::Value value) { return change_manifest([&](auto& root) { (*root.find("languages")->as_array())[0].as_object()->set("block_comment", std::move(value)); }); };
    const auto parsed = parse_manifest(field(json::Array{"<!--", "-->"})); REQUIRE(parsed);
    CHECK(parsed->languages[0].block_comment == BlockComment{"<!--", "-->"});
    for (const auto& invalid : {json::Value(true), json::Value("<!--"), json::Value(json::Array{}), json::Value(json::Array{"<!--"}),
         json::Value(json::Array{"", "-->"}), json::Value(json::Array{"<!--", 1}), json::Value(json::Array{"a b", "end"}),
         json::Value(json::Array{"start", std::string(33, '!')}), json::Value(json::Array{"a", "b", "c"})})
        CHECK_FALSE(parse_manifest(field(invalid)));
}

TEST_CASE("packages: symbol query resources are optional and validated") {
    const auto plain = parse_manifest(kManifest); REQUIRE(plain); CHECK(plain->languages[0].symbols.empty());
    const auto field = [&](json::Value value) { return change_manifest([&](auto& root) { (*root.find("languages")->as_array())[0].as_object()->set("symbols", std::move(value)); }); };
    const auto valid = parse_manifest(field(json::Array{"queries/symbols.scm"})); REQUIRE(valid); CHECK(valid->languages[0].symbols == std::vector<std::string>{"queries/symbols.scm"});
    for (const auto& invalid : {json::Value(true), json::Value("symbols.scm"), json::Value(json::Array{"../symbols.scm"}), json::Value(json::Array{""}), json::Value(json::Array{"a", "a"}), json::Value(json::Array{1})}) CHECK_FALSE(parse_manifest(field(invalid)));
}
