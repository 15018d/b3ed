// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "plugins/languages.hpp"
#include "syntax/builtin_resources.hpp"
#include "platform/fs.hpp"
#include <algorithm>

namespace b3ed::plugins {
namespace {
constexpr std::size_t kQueryBudget = std::size_t{4} << 20U;
syntax::LanguageResources resources(const std::vector<std::shared_ptr<const PreparedLanguagePackage>>& packages) {
    const auto builtin = syntax::builtin_language_resources();
    return {
        .grammar = [packages, builtin](std::string_view package, std::string_view resource) -> Result<syntax::GrammarResource> {
            if (packages::builtin_registry().package(package)) return builtin.grammar(package, resource);
            for (const auto& item : packages) {
                if (!item->languages || item->languages->specs().empty() || item->languages->specs().front().package != package) continue;
                const auto entry = item->grammars.find(resource);
                if (entry != item->grammars.end()) return entry->second;
            }
            return Error{0, "Unknown package grammar: " + std::string(resource)};
        },
        .query = [packages, builtin](std::string_view package, std::string_view resource) -> Result<std::string> {
            if (packages::builtin_registry().package(package)) return builtin.query(package, resource);
            for (const auto& item : packages) {
                if (!item->languages || item->languages->specs().empty() || item->languages->specs().front().package != package) continue;
                const auto entry = item->queries.find(resource);
                if (entry != item->queries.end()) return entry->second;
            }
            return Error{0, "Unknown package query: " + std::string(resource)};
        },
    };
}
Result<std::string> builtin_query(std::string_view id) {
    const bool symbols = id.ends_with("/symbols");
    if (symbols) id.remove_suffix(8);
    const auto& specs = syntax::Languages::builtin().specs();
    const auto spec = std::ranges::find(specs, id, &syntax::LanguageSpec::id);
    if (spec == specs.end()) return Error{0, "Unknown builtin query language: " + std::string(id)};
    std::string text;
    for (const auto& query : symbols ? spec->symbol_queries : spec->highlight_queries) { text += query; text += '\n'; }
    return text;
}
Result<std::shared_ptr<const PreparedLanguagePackage>> prepare(const Resource& resource, const std::function<bool()>& cancelled) {
    const auto manifest = packages::parse_manifest(resource.text);
    if (!manifest) return manifest.error();
    auto prepared = std::make_shared<PreparedLanguagePackage>();
    prepared->contribution = resource.id; prepared->source = resource.text;
    prepared->files.push_back(resource.path);
    std::size_t loaded_bytes = 0;
    for (const auto& language : manifest->languages) {
        if (cancelled && cancelled()) return Error{0, "Language catalog cancelled"};
        if (!language.grammar.starts_with("builtin/")) return Error{0, "Expected builtin/<language> grammar; native modules are not supported yet"};
        const auto& specs = syntax::Languages::builtin().specs();
        const auto base = std::ranges::find(specs, std::string_view(language.grammar).substr(8), &syntax::LanguageSpec::id);
        if (base == specs.end()) return Error{0, "Unknown builtin grammar: " + language.grammar};
        prepared->grammars.emplace(language.grammar, syntax::GrammarResource{base->grammar, base->grammar_owner});
        for (const auto* queries : {&language.highlights, &language.symbols}) {
          for (const auto& query : *queries) {
            if (prepared->queries.contains(query)) continue;
            Result<std::string> text = Error{0, "Invalid query resource"};
            if (query.starts_with("builtin/")) { text = builtin_query(std::string_view(query).substr(8)); }
            else {
                const auto path = (resource.path.parent_path() / fs::from_utf8(query)).lexically_relative(resource.root).generic_u8string();
                const std::string name(path.begin(), path.end());
                const auto resolved = resource_path(resource.root, name);
                if (!resolved) return resolved.error();
                prepared->files.push_back(*resolved);
                text = read_resource(resource.root, name);
            }
            if (!text) return text.error();
            if (text->size() > kQueryBudget - loaded_bytes) return Error{0, "Package query resources exceed 4 MiB"};
            loaded_bytes += text->size();
            prepared->queries.emplace(query, std::move(*text));
          }
        }
    }
    packages::Registry registry;
    const auto added = registry.add(resource.text);
    if (!added) return added.error();
    const syntax::LanguageResources provider{
        .grammar = [prepared](std::string_view, std::string_view name) -> Result<syntax::GrammarResource> {
            const auto found = prepared->grammars.find(name);
            if (found == prepared->grammars.end()) return Error{0, "Missing package grammar"};
            return found->second;
        },
        .query = [prepared](std::string_view, std::string_view name) -> Result<std::string> {
            const auto found = prepared->queries.find(name);
            if (found == prepared->queries.end()) return Error{0, "Missing package query"};
            return found->second;
        },
    };
    auto languages = syntax::Languages::create(registry, provider);
    if (!languages) return languages.error();
    prepared->languages = std::move(*languages);
    for (const auto& spec : prepared->languages->specs()) {
        if (cancelled && cancelled()) return Error{0, "Language catalog cancelled"};
        const auto language = prepared->languages->get(spec.id);
        if (!language || !language->query()) return Error{0, language ? language->error() : "Cannot compile language"};
        for (const auto* queries : {&spec.highlight_queries, &spec.symbol_queries})
            for (const auto& query : *queries) prepared->query_bytes += query.size();
    }
    return std::shared_ptr<const PreparedLanguagePackage>(std::move(prepared));
}
}  // namespace
std::shared_ptr<const syntax::Language> LanguageCatalog::get(std::string_view id) const {
    if (packages::builtin_registry().language(id)) return syntax::Languages::builtin().get(id);
    for (const auto& package : packages)
        if (const auto language = package->languages->get(id)) return language;
    return nullptr;
}
Result<std::shared_ptr<const LanguageCatalog>> prepare_languages(const Catalog& plugins,
    const std::shared_ptr<const LanguageCatalog>& previous, const std::function<bool()>& cancelled) {
    if (cancelled && cancelled()) return Error{0, "Language catalog cancelled"};
    auto result = std::make_shared<LanguageCatalog>();
    result->registry = packages::builtin_registry();
    std::size_t bytes = 0;
    for (const auto& spec : syntax::Languages::builtin().specs())
        for (const auto* queries : {&spec.highlight_queries, &spec.symbol_queries})
            for (const auto& query : *queries) bytes += query.size();
    for (const auto& owner : plugins.plugins) {
        for (const auto& contribution : owner.contributions) {
            if (contribution.kind != ResourceKind::LanguagePackage) continue;
            if (cancelled && cancelled()) return Error{0, "Language catalog cancelled"};
            const auto id = "plugin:" + owner.id + "/" + contribution.id;
            const auto* resource = plugins.resource(id, ResourceKind::LanguagePackage);
            auto candidate = [&]() -> Result<std::shared_ptr<const PreparedLanguagePackage>> {
                if (!resource) return Error{0, "Language manifest is unavailable"};
                // Коллизии и пределы реестра проверяются до чтения и компиляции запросов.
                auto admission = result->registry;
                const auto allowed = admission.add(resource->text);
                if (!allowed) return allowed.error();
                return prepare(*resource, cancelled);
            }();
            const auto add = [&](const std::shared_ptr<const PreparedLanguagePackage>& package) -> Status {
                if (package->query_bytes > kQueryBudget - bytes) return Error{0, "Language catalog exceeds its query budget"};
                auto registry = result->registry;
                const auto added = registry.add(package->source);
                if (!added) return added.error();
                bytes += package->query_bytes;
                result->registry = std::move(registry);
                result->packages.push_back(package);
                return {};
            };
            const auto status = candidate ? add(*candidate) : Status(candidate.error());
            if (status) continue;
            result->diagnostics.push_back(id + ": " + status.error().message);
            if (previous) {
                const auto found = std::ranges::find(previous->packages, id, [](const auto& item) { return item->contribution; });
                if (found != previous->packages.end() && add(*found))
                    result->diagnostics.push_back(id + ": keeping the previous valid language package");
            }
        }
    }
    auto languages = syntax::Languages::create(result->registry, resources(result->packages));
    if (!languages) return languages.error();
    result->languages = std::move(*languages);
    return std::shared_ptr<const LanguageCatalog>(std::move(result));
}
}  // namespace b3ed::plugins
