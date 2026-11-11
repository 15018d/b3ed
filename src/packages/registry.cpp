// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "packages/registry.hpp"

#include <algorithm>

namespace b3ed::packages {
Status Registry::add(std::string_view source) {
    if (packages_.size() >= 64 || source.size() > (std::size_t{4} << 20U) - source_bytes_)
        return Error{0, "Package registry exceeds 64 packages or 4 MiB of manifests"};
    auto manifest = parse_manifest(source);
    if (!manifest) return manifest.error();
    if (package(manifest->id)) return Error{0, "Package is already registered: " + manifest->id};
    if (languages_ + manifest->languages.size() > 256 || servers_ + manifest->language_servers.size() > 128)
        return Error{0, "Package registry exceeds 256 languages or 128 servers"};
    for (const auto& entry : manifest->languages)
        if (language(entry.id)) return Error{0, "Language is already registered: " + entry.id};
    for (const auto& entry : manifest->language_servers)
        if (server(entry.name)) return Error{0, "Language server is already registered: " + entry.name};
    // Все проверки выполнены: только здесь пакет становится видимым.
    languages_ += manifest->languages.size();
    servers_ += manifest->language_servers.size();
    source_bytes_ += source.size();
    packages_.push_back(std::make_shared<const Manifest>(std::move(*manifest)));
    return {};
}
const Manifest* Registry::package(std::string_view id) const {
    for (const auto& manifest : packages_)
        if (manifest->id == id) return manifest.get();
    return nullptr;
}
const LanguageDefinition* Registry::language(std::string_view id) const {
    for (const auto& manifest : packages_) {
        const auto entry = std::ranges::find(manifest->languages, id, &LanguageDefinition::id);
        if (entry != manifest->languages.end()) return &*entry;
    }
    return nullptr;
}
const LanguageServer* Registry::server(std::string_view name) const {
    for (const auto& manifest : packages_) {
        const auto entry = std::ranges::find(manifest->language_servers, name, &LanguageServer::name);
        if (entry != manifest->language_servers.end()) return &*entry;
    }
    return nullptr;
}
}  // namespace b3ed::packages
