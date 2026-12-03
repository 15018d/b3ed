// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Общий контракт меню плагинов; проверка и фильтры не зависят от UI и Lua.
#include "plugins/manifest.hpp"
#include "plugins/validation.hpp"

namespace b3ed::plugins {
Result<std::vector<MenuContribution>> parse_menus(const json::Value& value,
                                                  const std::vector<Command>& commands) {
    const auto* items = value.as_array();
    if (!items || items->size() > 32) return Error{0, "Plugin can declare at most 32 menu items"};
    std::vector<MenuContribution> result;
    for (const auto& item : *items) {
        const auto* object = item.as_object();
        if (!object) return Error{0, "Plugin menu item must be an object"};
        for (const auto& [key, unused] : *object)
            if (key != "menu" && key != "command" && key != "caption" && key != "args" &&
                key != "when" && key != "open_document")
                return Error{0, "Unknown plugin menu field: " + key};
        const auto* menu = item.find("menu");
        const auto* command = item.find("command");
        if (!menu || !menu->as_string() || !valid_id(*menu->as_string()) ||
            (menu->as_string()->starts_with("context.") &&
             *menu->as_string() != "context.sidebar") ||
            !command || !command->as_string() ||
            std::ranges::find(commands, *command->as_string(), &Command::name) == commands.end())
            return Error{0, "Plugin menu requires a menu id and a declared local command"};
        MenuContribution entry;
        entry.menu = *menu->as_string();
        entry.command = *command->as_string();
        if (const auto* caption = item.find("caption")) {
            if (!caption->as_string() || caption->as_string()->empty() ||
                caption->as_string()->size() > 256 ||
                std::ranges::any_of(*caption->as_string(),
                                    [](unsigned char c) { return c < 32 || c == 127; }))
                return Error{
                    0,
                    "Plugin menu caption must be a nonempty single line up to 256 bytes",
                };
            entry.caption = *caption->as_string();
        }
        if (const auto* args = item.find("args")) {
            if (!args->as_object() || json::write(*args).size() > 8192)
                return Error{0, "Plugin menu args must be an object up to 8 KiB"};
            entry.args = *args->as_object();
        }
        if (const auto* open = item.find("open_document")) {
            if (!open->as_bool() || (*open->as_bool() && entry.menu != "context.sidebar"))
                return Error{
                    0,
                    "open_document must be a boolean and is only supported in context.sidebar",
                };
            entry.open_document = *open->as_bool();
        }
        if (const auto* when = item.find("when")) {
            if (!when->as_object()) return Error{0, "Plugin menu when must be an object"};
            for (const auto& [key, unused] : *when->as_object())
                if (key != "kind" && key != "extensions")
                    return Error{0, "Unknown plugin menu condition: " + key};
            if (const auto* kind = when->find("kind")) {
                if (!kind->as_string() ||
                    (*kind->as_string() != "file" && *kind->as_string() != "directory"))
                    return Error{0, "Plugin menu kind must be file or directory"};
                entry.directory = *kind->as_string() == "directory";
            }
            if (const auto* extensions = when->find("extensions")) {
                if (!extensions->as_array() || extensions->as_array()->size() > 32)
                    return Error{0, "Plugin menu supports up to 32 extensions"};
                entry.extensions.emplace();
                for (const auto& extension : *extensions->as_array()) {
                    if (!extension.as_string() || !valid_id(*extension.as_string()) ||
                        extension.as_string()->find('.') != std::string::npos ||
                        std::ranges::find(*entry.extensions, *extension.as_string()) !=
                            entry.extensions->end())
                        return Error{
                            0,
                            "Plugin menu extensions must be unique lowercase ids without dots",
                        };
                    entry.extensions->push_back(*extension.as_string());
                }
            }
        }
        if (entry.directory == true && (entry.open_document || entry.extensions))
            return Error{0, "Directory menu items cannot open documents or filter extensions"};
        result.push_back(std::move(entry));
    }
    return result;
}
bool matches_menu(const MenuContribution& item, std::string_view menu, std::string_view path,
                  bool directory) {
    if (item.menu != menu || (item.directory && (path.empty() || *item.directory != directory)))
        return false;
    if (item.open_document && (path.empty() || directory)) return false;
    if (!item.extensions) return true;
    if (path.empty() || directory) return false;
    const auto slash = path.find_last_of("/\\");
    const auto dot = path.find_last_of('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash))
        return false;
    std::string extension(path.substr(dot + 1));
    for (auto& c : extension)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return std::ranges::find(*item.extensions, extension) != item.extensions->end();
}
}  // namespace b3ed::plugins
