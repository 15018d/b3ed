// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Скриптовые расширения — отдельный контракт от декларативных языковых пакетов.
#include <filesystem>
#include <string>
#include <vector>

#include "core/json.hpp"

namespace b3ed::plugins {
inline constexpr std::size_t kWireLimit = std::size_t{8} << 20U;
struct Command {
    std::string name;
    std::string title;
};
struct Manifest {
    std::string id;
    std::string name;
    std::string entry;
    std::vector<Command> commands;
    std::vector<std::string> events;
    std::vector<std::string> dependencies;
    std::filesystem::path root;
    std::string source;
};
struct Catalog {
    std::vector<Manifest> plugins;  // зависимости раньше потребителей
    std::vector<std::string> diagnostics;
};
Result<Manifest> parse_manifest(std::string_view text);
Result<std::string> read_resource(const std::filesystem::path& root, std::string_view relative,
                                  std::size_t limit = std::size_t{256} * 1024);
Catalog discover(const std::filesystem::path& root, const std::vector<std::string>& disabled);
std::string command_id(const Manifest& manifest, std::string_view local);
}  // namespace b3ed::plugins
