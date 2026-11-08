// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/editor_commands.hpp"

#include <array>
#include <utility>

namespace b3ed::ui {
namespace {

constexpr std::array kCommands = {
#define B3ED_ENTRY(id, name) std::pair{EditorCommand::id, std::string_view(name)},
    B3ED_EDITOR_COMMANDS(B3ED_ENTRY)
#undef B3ED_ENTRY
};

}  // namespace

std::string_view command_name(EditorCommand c) noexcept {
    return kCommands[static_cast<std::size_t>(c)].second;
}

std::optional<EditorCommand> editor_command_from_name(std::string_view name) noexcept {
    for (const auto& [id, n] : kCommands)
        if (n == name) return id;
    return std::nullopt;
}

}  // namespace b3ed::ui
