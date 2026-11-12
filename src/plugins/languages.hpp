// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Готовый языковой снимок: метаданные и уже скомпилированные пакетные запросы.
// Все файлы и tree-sitter-запросы подготавливаются до публикации, вне UI.
#include <map>
#include "plugins/manifest.hpp"
#include "packages/registry.hpp"
#include "syntax/language.hpp"

namespace b3ed::plugins {
struct PreparedLanguagePackage {
    std::string contribution;
    std::string source;
    std::map<std::string, syntax::GrammarResource, std::less<>> grammars;
    std::map<std::string, std::string, std::less<>> queries;
    std::vector<std::filesystem::path> files;
    std::shared_ptr<syntax::Languages> languages;
    std::size_t query_bytes = 0;
};
struct LanguageCatalog {
    packages::Registry registry;
    std::unique_ptr<syntax::Languages> languages;
    std::vector<std::shared_ptr<const PreparedLanguagePackage>> packages;
    std::vector<std::string> diagnostics;
    std::shared_ptr<const syntax::Language> get(std::string_view id) const;
};
// Предыдущая исправная версия сохраняется только для всё ещё объявленного вклада.
// Снятый/отключённый владелец никогда не восстанавливается из старого снимка.
Result<std::shared_ptr<const LanguageCatalog>> prepare_languages(
    const Catalog& plugins, const std::shared_ptr<const LanguageCatalog>& previous = {},
    const std::function<bool()>& cancelled = {});
}  // namespace b3ed::plugins
