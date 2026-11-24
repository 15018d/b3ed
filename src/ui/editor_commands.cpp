// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/editor_commands.hpp"

#include <format>
#include <string>

#include "ui/editor_controller.hpp"
#include "core/utf8.hpp"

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

Status register_editor_commands(commands::CommandRegistry& registry, const std::function<EditorController*()>& active,
                                const std::function<EditorController*()>& source) {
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
    if (const auto status = registry.add({"editor.select_range", "Select Source Range", true}, [active, source](const json::Object& args) -> Status {
        auto* editor = source ? source() : active();
        const auto* begin = args.find("start"); const auto* finish = args.find("finish");
        if (!editor || !begin || !finish || !begin->is_integer() || !finish->is_integer()) return Error{0, "Select range requires an editor, start and finish"};
        const auto start = begin->as_integer().value_or(-1); const auto end = finish->as_integer().value_or(-1);
        const auto& text = editor->document().text();
        if (start < 0 || end < start || static_cast<std::uint64_t>(end) > text.size()) return Error{0, "Invalid selection range"};
        const auto boundary = [&](std::size_t at) { return at == text.size() || !utf8::is_continuation(static_cast<unsigned char>(text.at(at))); };
        if (!boundary(static_cast<std::size_t>(start)) || !boundary(static_cast<std::size_t>(end))) return Error{0, "Selection splits UTF-8"};
        editor->set_selections(SelectionSet(Selection::range(static_cast<std::size_t>(start), static_cast<std::size_t>(end))));
        editor->reveal_primary(); return {};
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
