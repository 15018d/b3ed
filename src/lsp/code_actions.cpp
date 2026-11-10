// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/code_actions.hpp"

#include <algorithm>

#include "core/utf8.hpp"

namespace b3ed::lsp {
namespace {
std::string string_of(const json::Value* value) {
    const auto* text = value ? value->as_string() : nullptr;
    return text ? *text : std::string();
}
std::optional<ServerCommand> parse_command(const json::Value& value) {
    ServerCommand command;
    command.name = string_of(value.find("command"));
    if (command.name.empty() || !utf8::is_valid(command.name)) return std::nullopt;
    if (const auto* arguments = value.find("arguments")) {
        const auto* array = arguments->as_array();
        if (!array) return std::nullopt;
        command.arguments = *array;
    }
    return command;
}
}  // namespace

bool action_kind_matches(std::string_view kind, std::string_view requested) {
    return requested.empty() || kind == requested ||
           (kind.size() > requested.size() && kind.starts_with(requested) &&
            kind[requested.size()] == '.');
}

std::vector<CodeAction> parse_code_actions(const json::Value& result, std::string_view requested) {
    std::vector<CodeAction> actions;
    const auto* array = result.as_array();
    if (!array) return actions;
    for (const auto& value : *array) {
        CodeAction action;
        action.title = string_of(value.find("title"));
        if (action.title.empty() || !utf8::is_valid(action.title)) continue;
        std::ranges::replace_if(
            action.title, [](char c) { return c == '\n' || c == '\r' || c == '\t'; }, ' ');
        action.raw = value;
        action.kind = string_of(value.find("kind"));
        const auto* command = value.find("command");
        action.literal = !command || !command->as_string();
        // У старого Command нет kind; его принадлежность виду определяет сервер.
        if (!action_kind_matches(action.kind, requested) &&
            (action.literal || !action.kind.empty()))
            continue;
        if (!action.literal) {
            action.command = parse_command(value);
            if (!action.command) continue;
        } else {
            if (const auto* preferred = value.find("isPreferred"))
                action.preferred = preferred->as_bool().value_or(false);
            if (const auto* disabled = value.find("disabled")) {
                action.disabled = string_of(disabled->find("reason"));
                if (action.disabled.empty()) action.disabled = "Action is unavailable";
            }
            if (const auto* edit = value.find("edit"); edit && !edit->is_null()) {
                if (!edit->is_object())
                    action.disabled = "Invalid workspace edit";
                else
                    action.edit = *edit;
            }
            if (command && !command->is_null()) {
                action.command = parse_command(*command);
                if (!action.command) action.disabled = "Invalid server command";
            }
        }
        actions.push_back(std::move(action));
    }
    std::ranges::stable_sort(actions, [](const CodeAction& a, const CodeAction& b) {
        if (a.disabled.empty() != b.disabled.empty()) return a.disabled.empty();
        return a.preferred && !b.preferred;
    });
    return actions;
}

bool command_supported(const ServerCommand& command, const json::Value& capabilities) {
    const auto* provider = capabilities.find("executeCommandProvider");
    const auto* commands = provider ? provider->find("commands") : nullptr;
    const auto* list = commands ? commands->as_array() : nullptr;
    return list && std::ranges::any_of(*list, [&](const json::Value& value) {
               const auto* name = value.as_string();
               return name && *name == command.name;
           });
}

}  // namespace b3ed::lsp
