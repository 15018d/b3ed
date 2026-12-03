// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "plugins/manifest.hpp"
#include "plugins/builtin.hpp"
#include "plugins/validation.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <functional>

#include "core/utf8.hpp"
#include "plugins/settings.hpp"
#include "plugins/features.hpp"
#include "platform/fs.hpp"

namespace b3ed::plugins {
namespace {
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
        const bool language = key == "activation_languages";
        const bool valid = name && (language ? (!name->empty() && name->size() <= 128 && name->front() >= 'a' && name->front() <= 'z' &&
            std::ranges::all_of(*name, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == '+'; })) : valid_id(*name));
        if (!valid || std::ranges::find(result, *name) != result.end())
            return Error{0, "Invalid or duplicate name in " + std::string(key)};
        result.push_back(*name);
    }
    return result;
}
Status contributions(const json::Value& value, std::string_view key, ResourceKind kind, std::vector<Contribution>& output) {
    const auto* items = value.find(key);
    if (!items) return {};
    if (!items->as_array() || items->as_array()->size() > 32) return Error{0, "Expected up to 32 plugin resources"};
    std::set<std::string> ids;
    for (const auto& item : *items->as_array()) {
        const auto* id = item.find("id");
        const auto* name = item.find("name");
        const auto* path = item.find("path");
        if (!item.as_object() || item.as_object()->size() != 3 || !id || !id->as_string() || !valid_id(*id->as_string()) ||
            !ids.insert(*id->as_string()).second || !name || !name->as_string() || !line_ok(*name->as_string()) ||
            !path || !path->as_string() || !relative_ok(*path->as_string()) || !path->as_string()->ends_with(".json"))
            return Error{0, "Plugin resource requires a unique id, name and relative JSON path"};
        if (output.size() >= 32) return Error{0, "Plugin can declare at most 32 resources"};
        output.push_back({kind, *id->as_string(), *name->as_string(), *path->as_string()});
    }
    return {};
}
}  // namespace
Result<Manifest> parse_manifest(std::string_view text) {
    if (text.size() > std::size_t{64} * 1024 || !utf8::is_valid(text)) return Error{0, "Plugin manifest must be UTF-8 and at most 64 KiB"};
    const auto root = json::parse(text, {.max_depth = 16, .reject_duplicate_keys = true});
    if (!root) return root.error();
    if (!root->as_object()) return Error{0, "Plugin manifest must be an object"};
    for (const auto& [key, unused] : *root->as_object())
        if (key != "api_version" && key != "id" && key != "name" && key != "entry" && key != "commands" && key != "events" && key != "dependencies" && key != "requires_features" && key != "contributes" && key != "activation_languages" && key != "activation_extensions")
            return Error{0, "Unknown plugin manifest key: " + key};
    const auto* version = root->find("api_version");
    if (!version || !version->is_integer() || version->as_integer() != kApiVersion)
        return Error{0, "Plugin requires unsupported api_version (expected " + std::to_string(kApiVersion) + ")"};
    Manifest result;
    result.source = std::string(text);
    for (const auto* key : {"id", "name"}) {
        const auto* value = root->find(key);
        if (!value || !value->as_string() || !line_ok(*value->as_string())) return Error{0, "Invalid plugin field: " + std::string(key)};
        if (key == std::string_view("id")) result.id = *value->as_string();
        else result.name = *value->as_string();
    }
    if (!valid_id(result.id)) return Error{0, "Invalid plugin id"};
    if (const auto* entry = root->find("entry")) {
        if (!entry->as_string() || !relative_ok(*entry->as_string()) || !entry->as_string()->ends_with(".lua"))
            return Error{0, "Invalid Lua entry path"};
        result.entry = *entry->as_string();
    }
    if (root->find("activation_languages")) {
        auto languages = names(*root, "activation_languages");
        if (!languages) return languages.error();
        if (result.entry.empty()) return Error{0, "Language activation requires a Lua entry"};
        result.activation_languages = std::move(*languages);
    }
    if (root->find("activation_extensions")) {
        auto extensions = names(*root, "activation_extensions");
        if (!extensions) return extensions.error();
        for (const auto& extension : *extensions) if (extension.find('.') != std::string::npos) return Error{0, "Activation extensions omit the dot"};
        if (result.entry.empty()) return Error{0, "Extension activation requires a Lua entry"};
        result.activation_extensions = std::move(*extensions);
    }
    auto events = names(*root, "events");
    auto dependencies = names(*root, "dependencies");
    auto required = names(*root, "requires_features");
    if (!events) return events.error();
    if (!dependencies) return dependencies.error();
    if (!required) return required.error();
    for (const auto& event : *events)
        if (event != "startup" && event != "document_opened" && event != "document_saved" &&
            event != "document_changed" && event != "document_closed" && event != "completion_requested") return Error{0, "Unsupported plugin event: " + event};
    if (std::ranges::find(*dependencies, result.id) != dependencies->end()) return Error{0, "Plugin cannot depend on itself"};
    result.events = std::move(*events);
    result.dependencies = std::move(*dependencies);
    result.requires_features = std::move(*required);
    if (const auto* commands = root->find("commands")) {
        const auto* array = commands->as_array();
        if (!array || array->size() > 32) return Error{0, "Plugin can declare at most 32 commands"};
        for (const auto& item : *array) {
            if (!item.as_object() || item.as_object()->size() != 2) return Error{0, "Command requires name and title"};
            const auto* name = item.find("name");
            const auto* title = item.find("title");
            if (!name || !name->as_string() || !valid_id(*name->as_string()) || !title || !title->as_string() || !line_ok(*title->as_string()))
                return Error{0, "Invalid plugin command"};
            if (std::ranges::find(result.commands, *name->as_string(), &Command::name) != result.commands.end()) return Error{0, "Duplicate plugin command"};
            result.commands.push_back({*name->as_string(), *title->as_string()});
        }
    }
    if (result.entry.empty() && (!result.commands.empty() || !result.events.empty())) return Error{0, "Lua commands and events require an entry"};
    if (const auto* resources = root->find("contributes")) {
        if (!resources->as_object()) return Error{0, "Plugin contributes must be an object"};
        for (const auto& [key, unused] : *resources->as_object())
            if (key != "color_themes" && key != "icon_themes" && key != "language_packages" &&
                key != "settings" && key != "menus")
                return Error{0, "Unknown plugin contribution: " + key};
        if (const auto* declarations = resources->find("menus")) {
            auto menus = parse_menus(*declarations, result.commands);
            if (!menus) return menus.error();
            result.menus = std::move(*menus);
        }
        if (const auto* declarations = resources->find("settings")) {
            auto settings = parse_settings(*declarations);
            if (!settings) return settings.error();
            result.settings = std::move(*settings);
        }
        for (const auto& [key, kind] : {std::pair{"color_themes", ResourceKind::ColorTheme},
                                      std::pair{"icon_themes", ResourceKind::IconTheme},
                                      std::pair{"language_packages", ResourceKind::LanguagePackage},}) {
            const auto status = contributions(*resources, key, kind, result.contributions);
            if (!status) return status.error();
        }
    }
    if (const auto supported = check_required_features(result.requires_features); !supported)
        return Error{0, result.id + ": " + supported.error().message};
    return result;
}
Result<std::filesystem::path> resource_path(const std::filesystem::path& root, std::string_view relative) {
    if (!relative_ok(relative)) return Error{0, "Invalid plugin resource path"};
    std::error_code error;
    const auto base = std::filesystem::canonical(root, error);
    if (error) return Error{0, "Cannot resolve plugin directory"};
    const auto path = std::filesystem::canonical(base / fs::from_utf8(relative), error);
    if (error) return Error{0, "Cannot resolve plugin resource: " + std::string(relative)};
    const auto local = path.lexically_relative(base);
    if (local.empty() || local.is_absolute() || *local.begin() == ".." || !std::filesystem::is_regular_file(path, error))
        return Error{0, "Plugin resource is outside its directory or is not a regular file"};
    return path;
}
Result<std::string> read_resource(const std::filesystem::path& root, std::string_view relative, std::size_t limit) {
    const auto path = resource_path(root, relative);
    if (!path) return path.error();
    std::error_code error;
    const auto size = std::filesystem::file_size(*path, error);
    if (error || size > limit) return Error{0, "Plugin resource exceeds its size limit"};
    std::ifstream input(*path, std::ios::binary);
    if (!input) return Error{0, "Cannot read plugin resource"};
    std::string bytes(static_cast<std::size_t>(size), '\0');
    input.read(bytes.data(), static_cast<std::streamsize>(size));
    if (input.bad() || input.gcount() != static_cast<std::streamsize>(size) || input.peek() != std::char_traits<char>::eof())
        return Error{0, "Plugin resource changed while reading"};
    if (!utf8::is_valid(bytes) || bytes.find('\0') != std::string::npos) return Error{0, "Plugin resource must be UTF-8 text"};
    return bytes;
}
bool matches_activation(const Manifest& manifest, std::string_view language, std::string_view path) {
    if (!manifest.deferred_activation()) return true;
    if (manifest.activation_languages && std::ranges::find(*manifest.activation_languages, language) != manifest.activation_languages->end()) return true;
    if (!manifest.activation_extensions) return false;
    const auto slash = path.find_last_of("/\\");
    const auto dot = path.find_last_of('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) return false;
    std::string extension(path.substr(dot + 1));
    for (auto& c : extension) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return std::ranges::find(*manifest.activation_extensions, extension) != manifest.activation_extensions->end();
}
std::string command_id(const Manifest& manifest, std::string_view local) { return "plugin." + manifest.id + "." + std::string(local); }
const Resource* Catalog::resource(std::string_view id, ResourceKind kind) const {
    const auto found = std::ranges::find_if(resources, [&](const auto& item) { return item.id == id && item.kind == kind; });
    return found == resources.end() ? nullptr : &*found;
}

Catalog discover(const std::filesystem::path& root, const std::vector<std::string>& disabled, bool include_builtin) {
    Catalog result;
    std::error_code error;
    const bool exists = !root.empty() && std::filesystem::exists(root, error);
    std::vector<std::filesystem::path> directories;
    for (std::filesystem::directory_iterator it(exists ? std::filesystem::directory_iterator(root, error) : std::filesystem::directory_iterator{}); !error && it != std::filesystem::directory_iterator{}; it.increment(error)) {
        if (directories.size() >= 64) { result.diagnostics.emplace_back("Plugin directory exceeds 64 entries"); break; }
        directories.push_back(it->path());
    }
    if (error) result.diagnostics.push_back("Cannot enumerate plugins: " + error.message());
    std::ranges::sort(directories);
    std::map<std::string, Manifest, std::less<>> found;
    if (include_builtin) {
        auto bundled = builtin_manifest("markdown");
        if (bundled && std::ranges::find(disabled, bundled->id) == disabled.end()) {
            const auto id = bundled->id;
            found.emplace(id, std::move(*bundled));
        }
    }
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
        if (const auto existing = found.find(id); existing != found.end() && existing->second.builtin) {
            result.diagnostics.push_back("Reserved builtin plugin id: " + id); continue;
        }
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
    std::size_t resource_bytes = 0;
    for (const auto& plugin : result.plugins) {
        for (const auto& item : plugin.contributions) {
            const auto id = "plugin:" + plugin.id + "/" + item.id;
            const auto path = resource_path(plugin.root, item.path);
            auto text = read_resource(plugin.root, item.path);
            if (!path || !text) {
                result.diagnostics.push_back(id + ": " + (text ? path.error().message : text.error().message)); continue;
            }
            const auto parsed = json::parse(*text, {.max_depth = 32});
            if (!parsed || !parsed->as_object()) { result.diagnostics.push_back(id + ": resource must be a JSON object"); continue; }
            if (result.resources.size() >= 256 || text->size() > (std::size_t{4} << 20U) - resource_bytes) {
                result.diagnostics.push_back(id + ": plugin resource catalog exceeded its size limit"); continue;
            }
            resource_bytes += text->size();
            result.resources.push_back({item.kind, id, plugin.name + ": " + item.name, plugin.root, *path, std::move(*text)});
        }
    }
    return result;
}
}  // namespace b3ed::plugins
