// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// CodeAction/Command без UI: сохраняем исходный JSON для resolve, предпочитаемые
// действия идут первыми, недоступные остаются в списке с объяснением.

#include <optional>
#include <string>
#include <vector>

#include "core/json.hpp"

namespace b3ed::lsp {

struct ServerCommand {
    std::string name;
    json::Array arguments;
};
struct CodeAction {
    std::string title;
    std::string kind;
    std::string disabled;
    bool preferred = false;
    bool literal = true;
    std::optional<ServerCommand> command;
    std::optional<json::Value> edit;
    json::Value raw;
};

bool action_kind_matches(std::string_view kind, std::string_view requested);
std::vector<CodeAction> parse_code_actions(const json::Value& result,
                                           std::string_view requested = {});
bool command_supported(const ServerCommand& command, const json::Value& capabilities);

}  // namespace b3ed::lsp
