// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Декларативный языковой пакет: только данные, без tree-sitter, запуска процессов и I/O.
// Ресурсы принадлежат поставщику пакета; grammar/highlights — имена внутри пакета.
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/json.hpp"
#include "core/indent.hpp"
#include "core/comment_style.hpp"

namespace b3ed::packages {
struct LanguageDefinition {
    std::string id;
    std::string name;
    std::string scope;
    std::vector<std::string> extensions;
    std::vector<std::string> filenames;
    std::vector<std::string> interpreters;
    std::string grammar;
    std::vector<std::string> highlights;
    // NOLINTNEXTLINE(readability-redundant-member-init): совместимость агрегатных вызовов
    std::string line_comment = {};  // пусто — язык не поддерживает построчные комментарии
    IndentSyntax indentation = IndentSyntax::None;
    // NOLINTNEXTLINE(readability-redundant-member-init): агрегаты в GCC
    BlockComment block_comment = {};
    // NOLINTNEXTLINE(readability-redundant-member-init): агрегаты в GCC
    std::vector<std::string> symbols = {};
};
// NOLINTBEGIN(readability-redundant-member-init): агрегаты с designated init в GCC
struct LanguageServer {
    std::string name = {};
    std::vector<std::string> languages = {};
    std::vector<std::string> command = {};
    std::vector<std::string> root_markers = {};
    json::Value initialization_options = {};
    std::vector<std::pair<std::string, std::string>> language_ids = {};
    friend bool operator==(const LanguageServer&, const LanguageServer&) = default;
};
// NOLINTEND(readability-redundant-member-init)
struct Manifest {
    std::string id;
    std::string name;
    std::vector<LanguageDefinition> languages;
    std::vector<LanguageServer> language_servers;
};
Result<Manifest> parse_manifest(std::string_view text);
}  // namespace b3ed::packages
