// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "plugins/manifest.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <functional>

#include "core/utf8.hpp"
#include "platform/fs.hpp"

namespace b3ed::plugins {
namespace {
bool name_ok(std::string_view text) {
    return !text.empty() && text.size() <= 80 && text.front() >= 'a' && text.front() <= 'z' &&
        std::ranges::all_of(text, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'; });
}
bool line_ok(std::string_view text) {
    return !text.empty() && text.size() <= 256 && std::ranges::none_of(text, [](unsigned char c) { return c < 32 || c == 127; });
}
bool relative_ok(std::string_view name) {
    if (name.empty() || name.size() > 512 || name.find_first_of("\\:\0", 0, 3) != std::string_view::npos) return false;
    while (!name.empty()) {
        const auto slash = name.find('/');
        const auto part = name.substr(0, slash);
        if (!line_ok(part) || part == "." || part == "..") return false;
        if (slash == std::string_view::npos) return true;
        name.remove_prefix(slash + 1);
    }
    return false;
}
Result<std::vector<std::string>> names(const json::Value& root, std::string_view key) {
    const auto* value = root.find(key);
    if (!value) return std::vector<std::string>{};
    const auto* array = value->as_array();
    if (!array || array->size() > 32) return Error{0, "Expected up to 32 names: " + std::string(key)};
    std::vector<std::string> result;
    for (const auto& item : *array) {
        const auto* name = item.as_string();
        if (!name || !name_ok(*name) || std::ranges::find(result, *name) != result.end())
            return Error{0, "Invalid or duplicate name in " + std::string(key)};
        result.push_back(*name);
    }
    return result;
}
}  // namespace
Result<Manifest> parse_manifest(std::string_view text) {
    if (text.size() > std::size_t{64} * 1024 || !utf8::is_valid(text)) return Error{0, "Plugin manifest must be UTF-8 and at most 64 KiB"};
    const auto root = json::parse(text, {.max_depth = 16});
    if (!root) return root.error();
    if (!root->as_object()) return Error{0, "Plugin manifest must be an object"};
    for (const auto& [key, unused] : *root->as_object())
        if (key != "api_version" && key != "id" && key != "name" && key != "entry" && key != "commands" && key != "events" && key != "dependencies")
            return Error{0, "Unknown plugin manifest key: " + key};
    const auto* version = root->find("api_version");
    if (!version || !version->is_integer() || version->as_integer() != 1) return Error{0, "Plugin requires unsupported api_version (expected 1)"};
    Manifest result;
    result.source = std::string(text);
    for (const auto* key : {"id", "name", "entry"}) {
        const auto* value = root->find(key);
        if (!value || !value->as_string() || !line_ok(*value->as_string())) return Error{0, "Invalid plugin field: " + std::string(key)};
        if (key == std::string_view("id")) result.id = *value->as_string();
        else if (key == std::string_view("name")) result.name = *value->as_string();
        else result.entry = *value->as_string();
    }
    if (!name_ok(result.id) || !relative_ok(result.entry) || !result.entry.ends_with(".lua")) return Error{0, "Invalid plugin id or Lua entry path"};
    auto events = names(*root, "events");
    auto dependencies = names(*root, "dependencies");
    if (!events) return events.error();
    if (!dependencies) return dependencies.error();
    for (const auto& event : *events)
        if (event != "startup" && event != "document_opened" && event != "document_saved") return Error{0, "Unsupported plugin event: " + event};
    if (std::ranges::find(*dependencies, result.id) != dependencies->end()) return Error{0, "Plugin cannot depend on itself"};
    result.events = std::move(*events);
    result.dependencies = std::move(*dependencies);
    if (const auto* commands = root->find("commands")) {
        const auto* array = commands->as_array();
        if (!array || array->size() > 32) return Error{0, "Plugin can declare at most 32 commands"};
        for (const auto& item : *array) {
            if (!item.as_object() || item.as_object()->size() != 2) return Error{0, "Command requires name and title"};
            const auto* name = item.find("name");
            const auto* title = item.find("title");
            if (!name || !name->as_string() || !name_ok(*name->as_string()) || !title || !title->as_string() || !line_ok(*title->as_string()))
                return Error{0, "Invalid plugin command"};
            if (std::ranges::find(result.commands, *name->as_string(), &Command::name) != result.commands.end()) return Error{0, "Duplicate plugin command"};
            result.commands.push_back({*name->as_string(), *title->as_string()});
        }
    }
    return result;
}
Result<std::string> read_resource(const std::filesystem::path& root, std::string_view relative, std::size_t limit) {
    if (!relative_ok(relative)) return Error{0, "Invalid plugin resource path"};
    std::error_code error;
    const auto base = std::filesystem::canonical(root, error);
    if (error) return Error{0, "Cannot resolve plugin directory"};
    const auto path = std::filesystem::canonical(base / fs::from_utf8(relative), error);
    if (error) return Error{0, "Cannot resolve plugin resource: " + std::string(relative)};
    const auto local = path.lexically_relative(base);
    if (local.empty() || local.is_absolute() || *local.begin() == ".." || !std::filesystem::is_regular_file(path, error))
        return Error{0, "Plugin resource is outside its directory or is not a regular file"};
    const auto size = std::filesystem::file_size(path, error);
    if (error || size > limit) return Error{0, "Plugin resource exceeds its size limit"};
    std::ifstream input(path, std::ios::binary);
    if (!input) return Error{0, "Cannot read plugin resource"};
    std::string bytes(static_cast<std::size_t>(size), '\0');
    input.read(bytes.data(), static_cast<std::streamsize>(size));
    if (input.bad() || input.gcount() != static_cast<std::streamsize>(size) || input.peek() != std::char_traits<char>::eof())
        return Error{0, "Plugin resource changed while reading"};
    if (!utf8::is_valid(bytes) || bytes.find('\0') != std::string::npos) return Error{0, "Plugin resource must be UTF-8 text"};
    return bytes;
}
std::string command_id(const Manifest& manifest, std::string_view local) { return "plugin." + manifest.id + "." + std::string(local); }

Catalog discover(const std::filesystem::path& root, const std::vector<std::string>& disabled) {
    Catalog result;
    if (root.empty()) return result;
    std::error_code error;
    if (!std::filesystem::exists(root, error)) return result;
    std::vector<std::filesystem::path> directories;
    for (std::filesystem::directory_iterator it(root, error); !error && it != std::filesystem::directory_iterator{}; it.increment(error)) {
        if (directories.size() >= 64) { result.diagnostics.emplace_back("Plugin directory exceeds 64 entries"); break; }
        directories.push_back(it->path());
    }
    if (error) result.diagnostics.push_back("Cannot enumerate plugins: " + error.message());
    std::ranges::sort(directories);
    std::map<std::string, Manifest, std::less<>> found;
    std::set<std::string> duplicates;
    for (const auto& directory : directories) {
        if (!std::filesystem::is_directory(directory, error) || std::filesystem::is_symlink(directory, error)) continue;
        const auto source = read_resource(directory, "plugin.json", std::size_t{64} * 1024);
        if (!source) { result.diagnostics.push_back(fs::to_utf8(directory) + ": " + source.error().message); continue; }
        auto manifest = parse_manifest(*source);
        if (!manifest) { result.diagnostics.push_back(fs::to_utf8(directory) + ": " + manifest.error().message); continue; }
        if (std::ranges::find(disabled, manifest->id) != disabled.end()) continue;
        manifest->root = std::filesystem::canonical(directory, error);
        if (error) continue;
        const auto id = manifest->id;
        if (found.contains(id)) duplicates.insert(id);
        else found.emplace(id, std::move(*manifest));
    }
    for (const auto& id : duplicates) { found.erase(id); result.diagnostics.push_back("Duplicate plugin id: " + id); }
    // Точки допустимы и в id, и в локальном имени: полные имена также должны быть уникальны.
    std::map<std::string, std::string> owners;
    std::set<std::string> conflicts;
    for (const auto& [id, manifest] : found) {
        for (const auto& command : manifest.commands) {
            const auto [owner, inserted] = owners.emplace(command_id(manifest, command.name), id);
            if (!inserted) { conflicts.insert(id); conflicts.insert(owner->second); }
        }
    }
    for (const auto& id : conflicts) { found.erase(id); result.diagnostics.push_back("Conflicting plugin command namespace: " + id); }
    std::map<std::string, int, std::less<>> state;
    std::function<bool(const std::string&)> visit = [&](const std::string& id) {
        if (state[id] == 2) return true;
        if (state[id] == 1 || state[id] == 3) return false;
        const auto item = found.find(id);
        if (item == found.end()) return false;
        state[id] = 1;
        for (const auto& dependency : item->second.dependencies) {
            if (!visit(dependency)) { state[id] = 3; result.diagnostics.push_back(std::string(id).append(": missing, disabled or cyclic dependency ").append(dependency)); return false; }
        }
        state[id] = 2;
        result.plugins.push_back(item->second);
        return true;
    };
    for (const auto& [id, unused] : found) (void)visit(id);
    return result;
}
}  // namespace b3ed::plugins
