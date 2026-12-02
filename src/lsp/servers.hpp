// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Какие языковые серверы запускать: встроенные описания известных серверов (запускаются,
// если программа установлена — найдена в PATH) поверх — пользовательская настройка
// "lsp_servers" (только из пользовательского settings.json: чужая папка не должна
// запускать программы):
//
//   "lsp_servers": {
//       "clangd": { "command": ["clangd", "--background-index"] },   // изменить встроенный
//       "pyright": false,                                            // отключить
//       "zls": { "command": ["zls"], "languages": ["zig"], "root_markers": ["build.zig"] },
//   }

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "packages/manifest.hpp"
#include "platform/fs.hpp"

namespace b3ed::packages { class Registry; }

namespace b3ed::lsp {

// Описание из пакета; пользовательский lsp_servers переопределяет эти же поля.
using ServerSpec = packages::LanguageServer;

const std::vector<ServerSpec>& builtin_servers();

// Встроенные + пользовательские (настройка "lsp_servers"); ошибки описания — в diagnostics.
std::vector<ServerSpec> configured_servers(const json::Value& user_config, std::vector<std::string>& diagnostics);
std::vector<ServerSpec> configured_servers(const packages::Registry& registry, const json::Value& user_config,
                                          std::vector<std::string>& diagnostics);

// Сервер для языка (первый подходящий из списка) — nullptr, если такого нет.
const ServerSpec* server_for(const std::vector<ServerSpec>& servers, std::string_view language);

// languageId для LSP.
std::string lsp_language_id(const ServerSpec& spec, std::string_view language);

struct ServerLaunch {
    std::vector<std::string> argv;
    // Keep storage exclusive until after the server process has been destroyed.
    std::optional<fs::FileLock> storage_lock;
};
// Expand the standalone ${workspaceStorage} argument into private persistent storage.
// Concurrent windows use separate locked slots, including for the same project.
Result<ServerLaunch> prepare_command(const ServerSpec& spec, const std::filesystem::path& root,
                                      const std::optional<std::filesystem::path>& state);

// Корень проекта для файла: ближайший вверх каталог с одним из маркеров, не выше папки
// проекта (folder); нет маркеров — папка проекта, без неё — каталог файла.
std::filesystem::path find_root(const ServerSpec& spec, const std::filesystem::path& file,
                                const std::optional<std::filesystem::path>& folder);

}  // namespace b3ed::lsp
