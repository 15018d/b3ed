// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Скриптовые расширения — отдельный контракт от декларативных языковых пакетов.
#include <filesystem>
#include <cstdint>
#include <string>
#include <vector>

#include "core/json.hpp"
#include "config/settings.hpp"

namespace b3ed::plugins {
inline constexpr std::size_t kWireLimit = std::size_t{8} << 20U;
struct Command {
    std::string name;
    std::string title;
};
// Декларативные действия меню: локальная команда и фильтр выбранного ресурса.
struct MenuContribution {
    std::string menu;
    std::string command;
    std::string caption;
    json::Object args;
    std::optional<bool> directory;
    std::optional<std::vector<std::string>> extensions;
    bool open_document = false;
};
enum class ResourceKind : std::uint8_t { ColorTheme, IconTheme, LanguagePackage };
struct Contribution {
    ResourceKind kind;
    std::string id;
    std::string name;
    std::string path;
};
struct Resource {
    ResourceKind kind;
    std::string id;
    std::string label;
    std::filesystem::path root;
    std::filesystem::path path;
    std::string text;
};
struct Manifest {
    std::string id;
    std::string name;
    std::string entry;
    std::vector<Command> commands;
    std::vector<std::string> events;
    std::vector<std::string> dependencies;
    std::vector<std::string> requires_features;
    std::vector<Contribution> contributions;
    std::vector<MenuContribution> menus;
    std::vector<config::SettingSpec> settings;
    std::optional<std::vector<std::string>> activation_languages;
    std::optional<std::vector<std::string>> activation_extensions;
    bool deferred_activation() const noexcept { return activation_languages.has_value() || activation_extensions.has_value(); }
    std::filesystem::path root;
    std::string source;
    bool builtin = false;
};
struct Catalog {
    std::vector<Manifest> plugins;  // зависимости раньше потребителей
    std::vector<std::string> diagnostics;
    std::vector<Resource> resources;
    const Resource* resource(std::string_view id, ResourceKind kind) const;
};
// Общий контроль путей для текстовых ресурсов и бинарных шрифтов; вызывать только в фоне.
Result<std::filesystem::path> resource_path(const std::filesystem::path& root, std::string_view relative);
Result<Manifest> parse_manifest(std::string_view text);
Result<std::string> read_resource(const std::filesystem::path& root, std::string_view relative,
                                  std::size_t limit = std::size_t{256} * 1024);
Catalog discover(const std::filesystem::path& root, const std::vector<std::string>& disabled, bool include_builtin = false);
bool matches_activation(const Manifest& manifest, std::string_view language, std::string_view path);
std::string command_id(const Manifest& manifest, std::string_view local);
Result<std::vector<MenuContribution>> parse_menus(const json::Value& value,
                                                  const std::vector<Command>& commands);
bool matches_menu(const MenuContribution& item, std::string_view menu, std::string_view path,
                  bool directory);
}  // namespace b3ed::plugins
