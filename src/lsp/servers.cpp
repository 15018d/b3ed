// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/servers.hpp"

#include <algorithm>
#include <format>

#include "packages/registry.hpp"
#include "platform/content_digest.hpp"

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

std::vector<ServerSpec> package_servers(const packages::Registry& registry) {
    std::vector<ServerSpec> result;
    for (const auto& package : registry.packages())
        result.insert(result.end(), package->language_servers.begin(), package->language_servers.end());
    return result;
}

}  // namespace

const std::vector<ServerSpec>& builtin_servers() {
    static const std::vector<ServerSpec> servers = package_servers(packages::builtin_registry());
    return servers;
}

std::vector<ServerSpec> configured_servers(const json::Value& user_config, std::vector<std::string>& diagnostics) {
    return configured_servers(packages::builtin_registry(), user_config, diagnostics);
}

std::vector<ServerSpec> configured_servers(const packages::Registry& registry, const json::Value& user_config,
                                          std::vector<std::string>& diagnostics) {
    std::vector<ServerSpec> servers = package_servers(registry);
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

Result<ServerLaunch> prepare_command(const ServerSpec& spec, const std::filesystem::path& root,
                                      const std::optional<std::filesystem::path>& state) {
    ServerLaunch result{spec.command, std::nullopt};
    constexpr std::string_view token = "${workspaceStorage}";
    if (std::ranges::find(result.argv, token) == result.argv.end()) return result;
    if (!state) return Error{0, "Cannot locate language server storage"};
    const auto key = fs::content_digest(spec.name + "\n" + fs::to_generic_utf8(root.lexically_normal()));
    if (!key) return key.error();
    for (int slot = 0; slot < 64; ++slot) {
        const auto directory = *state / "lsp" / *key / std::to_string(slot);
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        if (error) return Error{error.value(), "Cannot create language server storage: " + error.message()};
        auto lock = fs::FileLock::try_lock(directory / "workspace.lock");
        if (!lock) {
            if (lock.error().code == fs::FileLock::kLockBusy) continue;
            return lock.error();
        }
        const auto data = std::filesystem::absolute(directory / "data", error);
        if (error) return Error{error.value(), "Cannot locate language server storage: " + error.message()};
        result.storage_lock.emplace(std::move(*lock));
        for (auto& argument : result.argv)
            if (argument == token) argument = fs::to_utf8(data);
        return result;
    }
    return Error{0, "All language server storage slots are in use"};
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
