// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Только связи с C-символами грамматик и встроенными байтами запросов.
#include "syntax/builtin_resources.hpp"

#include <array>

extern "C" {
const TSLanguage* tree_sitter_c();
const TSLanguage* tree_sitter_cpp();
const TSLanguage* tree_sitter_python();
const TSLanguage* tree_sitter_json();
const TSLanguage* tree_sitter_bash();
const TSLanguage* tree_sitter_go();
}
namespace b3ed::embedded {
extern const std::string_view query_c_highlights;
extern const std::string_view query_cpp_highlights;
extern const std::string_view query_python_highlights;
extern const std::string_view query_json_highlights;
extern const std::string_view query_bash_highlights;
extern const std::string_view query_go_highlights;
}
namespace b3ed::syntax {
namespace {
struct Grammar {
    std::string_view package;
    std::string_view resource;
    GrammarFactory factory;
};
constexpr std::array<Grammar, 6> kGrammars{{
    {"b3ed.c-cpp", "c", tree_sitter_c}, {"b3ed.c-cpp", "cpp", tree_sitter_cpp},
    {"b3ed.python", "python", tree_sitter_python},
    {"b3ed.json", "json", tree_sitter_json},
    {"b3ed.bash", "bash", tree_sitter_bash}, {"b3ed.go", "go", tree_sitter_go},
},};
struct Query {
    std::string_view package;
    std::string_view resource;
    const std::string_view* text;
};
using namespace b3ed::embedded;
constexpr std::array<Query, 6> kQueries{{
    {"b3ed.c-cpp", "queries/c.scm", &query_c_highlights},
    {"b3ed.c-cpp", "queries/cpp.scm", &query_cpp_highlights},
    {"b3ed.python", "queries/python.scm", &query_python_highlights},
    {"b3ed.json", "queries/json.scm", &query_json_highlights},
    {"b3ed.bash", "queries/bash.scm", &query_bash_highlights},
    {"b3ed.go", "queries/go.scm", &query_go_highlights},
},};
}  // namespace
LanguageResources builtin_language_resources() {
    return {
        .grammar = [](std::string_view package, std::string_view resource) -> Result<GrammarResource> {
            for (const auto& entry : kGrammars)
                if (entry.package == package && entry.resource == resource) return GrammarResource{entry.factory, {}};
            return Error{0, "Unknown grammar resource: " + std::string(package) + "/" + std::string(resource)};
        },
        .query = [](std::string_view package, std::string_view resource) -> Result<std::string> {
            for (const auto& entry : kQueries)
                if (entry.package == package && entry.resource == resource) return std::string(*entry.text);
            return Error{0, "Unknown query resource: " + std::string(package) + "/" + std::string(resource)};
        },
    };
}
}  // namespace b3ed::syntax
