// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/editor_commands.hpp"

#include <format>
#include <string>

#include "ui/editor_controller.hpp"

#include <array>

namespace b3ed::ui {
namespace {

struct Entry {
    EditorCommand id;
    std::string_view name;
    std::string_view title;
};

constexpr std::array kCommands = {
#define B3ED_ENTRY(id, name, title) Entry{EditorCommand::id, name, title},
    B3ED_EDITOR_COMMANDS(B3ED_ENTRY)
#undef B3ED_ENTRY
};

}  // namespace

std::string_view command_name(EditorCommand c) noexcept { return kCommands[static_cast<std::size_t>(c)].name; }

std::string_view command_title(EditorCommand c) noexcept { return kCommands[static_cast<std::size_t>(c)].title; }

std::optional<EditorCommand> editor_command_from_name(std::string_view name) noexcept {
    for (const Entry& e : kCommands)
        if (e.name == name) return e.id;
    return std::nullopt;
}

Status register_editor_commands(commands::CommandRegistry& registry, const std::function<EditorController*()>& active) {
    for (const Entry& e : kCommands) {
        auto st = registry.add({std::string(e.name), std::string(e.title), false},
                               [active, id = e.id, name = e.name](const json::Object& /*args*/) -> Status {
                                   EditorController* ed = active();
                                   if (!ed) return Error{0, std::format("{}: no active editor", name)};
                                   ed->execute(id);
                                   return {};
                               });
        if (!st) return st;
    }
    if (const auto status = registry.add({"editor.insert_snippet", "Insert Snippet", true}, [active](const json::Object& args) -> Status {
        auto* editor = active();
        const auto* value = args.find("text");
        if (!editor) return Error{0, "editor.insert_snippet: no active editor"};
        if (!value || !value->as_string()) return Error{0, "editor.insert_snippet requires text"};
        return editor->insert_snippet(*value->as_string());
    }); !status) return status;
    return registry.add({"editor.insert", "Insert Text", true}, [active](const json::Object& args) -> Status {
        EditorController* ed = active();
        if (!ed) return Error{0, "editor.insert: no active editor"};
        const json::Value* text = args.find("text");
        if (!text || !text->as_string()) return Error{0, R"(editor.insert: "text" (string) is required)"};
        ed->insert(*text->as_string());
        return {};
    });
}

}  // namespace b3ed::ui
