// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Проверка результата процесса до изменения редактора. Диапазоны — UTF-8 байты снимка.
#include "core/replace.hpp"
#include "core/json.hpp"
#include "plugins/quick_pick.hpp"
#include "plugins/panels.hpp"
#include "plugins/decorations.hpp"
#include "plugins/tasks.hpp"
#include "plugins/completions.hpp"
namespace b3ed::plugins {
struct RequestedCommand { std::string name; json::Object args; };
struct Effects {
    std::vector<TextReplacement> edits;
    std::vector<RequestedCommand> commands;
    std::vector<std::string> logs;
    std::string status;
    std::optional<QuickPickRequest> quick_pick;
    std::optional<CompletionSpec> completions;
    std::vector<PanelOperation> panels;
    std::vector<DecorationOperation> decorations;
    std::vector<TaskOperation> tasks;
};
Result<Effects> plan_effects(const json::Value& result, std::string_view text);
Result<Effects> plan_document_effects(const json::Value& result, const json::Value& context);
}  // namespace b3ed::plugins
