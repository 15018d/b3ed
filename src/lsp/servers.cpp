// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/servers.hpp"

#include <algorithm>
#include <format>

namespace b3ed::lsp {
namespace {

std::vector<std::string> strings_of(const json::Value* v) {
    std::vector<std::string> out;
    if (const json::Array* a = v ? v->as_array() : nullptr)
        for (const json::Value& x : *a)
            if (const std::string* s = x.as_string()) out.push_back(*s);
    return out;
}

bool within(const std::filesystem::path& p, const std::filesystem::path& dir) {
    const auto rel = p.lexically_relative(dir);
    return !rel.empty() && *rel.begin() != "..";
}

}  // namespace

const std::vector<ServerSpec>& builtin_servers() {
    static const std::vector<ServerSpec> servers = {
        {.name = "clangd",
         .languages = {"c", "cpp"},
         .command = {"clangd"},
         .root_markers = {"compile_commands.json", "compile_flags.txt", ".clangd", ".git"}},
        {.name = "pyright",
         .languages = {"python"},
         .command = {"pyright-langserver", "--stdio"},
         .root_markers = {"pyproject.toml", "setup.py", "setup.cfg", "requirements.txt", ".git"}},
        {.name = "rust-analyzer", .languages = {"rust"}, .command = {"rust-analyzer"}, .root_markers = {"Cargo.toml", ".git"}},
        {.name = "gopls", .languages = {"go"}, .command = {"gopls"}, .root_markers = {"go.mod", "go.work", ".git"}},
        {.name = "bash-language-server",
         .languages = {"bash"},
         .command = {"bash-language-server", "start"},
         .root_markers = {".git"},
         .language_ids = {{"bash", "shellscript"}}},
        {.name = "typescript-language-server",
         .languages = {"javascript", "typescript", "tsx"},
         .command = {"typescript-language-server", "--stdio"},
         .root_markers = {"package.json", "tsconfig.json", "jsconfig.json", ".git"},
         .language_ids = {{"tsx", "typescriptreact"}},},
        {.name = "vscode-json-language-server",
         .languages = {"json"},
         .command = {"vscode-json-language-server", "--stdio"},
         .root_markers = {".git"}},
    };
    return servers;
}

std::vector<ServerSpec> configured_servers(const json::Value& user_config, std::vector<std::string>& diagnostics) {
    std::vector<ServerSpec> servers = builtin_servers();
    const json::Object* config = user_config.as_object();
    if (!config) return servers;
    for (const auto& [name, value] : *config) {
        const auto it = std::ranges::find(servers, name, &ServerSpec::name);
        if (value.as_bool() == std::optional(false)) {  // отключить
            if (it != servers.end()) servers.erase(it);
            continue;
        }
        const json::Object* o = value.as_object();
        if (!o) {
            diagnostics.push_back(std::format(R"("lsp_servers": "{}": expected an object or false)", name));
            continue;
        }
        ServerSpec spec = it != servers.end() ? *it : ServerSpec{.name = name};
        if (const json::Value* c = o->find("command")) spec.command = strings_of(c);
        if (const json::Value* l = o->find("languages")) spec.languages = strings_of(l);
        if (const json::Value* r = o->find("root_markers")) spec.root_markers = strings_of(r);
        if (const json::Value* i = o->find("initialization_options")) spec.initialization_options = *i;
        if (spec.command.empty() || spec.languages.empty()) {
            diagnostics.push_back(std::format(R"("lsp_servers": "{}": "command" and "languages" are required)", name));
            continue;
        }
        if (it != servers.end()) {
            *it = std::move(spec);
        } else {
            servers.insert(servers.begin(), std::move(spec));  // свои — раньше встроенных
        }
    }
    return servers;
}

const ServerSpec* server_for(const std::vector<ServerSpec>& servers, std::string_view language) {
    for (const ServerSpec& s : servers)
        if (std::ranges::find(s.languages, language) != s.languages.end()) return &s;
    return nullptr;
}

std::string lsp_language_id(const ServerSpec& spec, std::string_view language) {
    for (const auto& [ours, theirs] : spec.language_ids)
        if (ours == language) return theirs;
    return std::string(language);
}

std::filesystem::path find_root(const ServerSpec& spec, const std::filesystem::path& file,
                                const std::optional<std::filesystem::path>& folder) {
    const std::filesystem::path start = file.parent_path();
    const bool in_folder = folder && within(file, *folder);
    std::error_code ec;
    for (std::filesystem::path dir = start;; dir = dir.parent_path()) {
        for (const std::string& marker : spec.root_markers)
            if (std::filesystem::exists(dir / marker, ec)) return dir;
        if (in_folder && dir == folder->lexically_normal()) break;  // не выше папки проекта
        if (dir == dir.parent_path() || dir.empty()) break;
    }
    return in_folder ? *folder : start;
}

}  // namespace b3ed::lsp
