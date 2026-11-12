// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Проверенный UI-контракт не зависит от виджетов и одинаков для VM и редактора.
#include "core/json.hpp"
namespace b3ed::plugins {
struct QuickPickItem {
    std::string id;
    std::string label;
    std::string detail;
    std::string hint;
    bool disabled = false;
};
struct QuickPick {
    std::string placeholder = "Select an item";
    std::string initial_text;
    std::vector<QuickPickItem> items;
};
struct QuickPickRequest {
    std::int64_t token = 0;
    QuickPick options;
};
Result<QuickPick> parse_quick_pick(const json::Value& value);
}  // namespace b3ed::plugins
