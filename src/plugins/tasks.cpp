// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/tasks.hpp"
#include <algorithm>

namespace b3ed::plugins {
bool task_id_ok(std::string_view id) {
    return !id.empty() && id.size() <= 80 && id.front() >= 'a' && id.front() <= 'z' &&
        std::ranges::all_of(id, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'; });
}
Result<TaskOperation> parse_task(const json::Value& value, bool cancel) {
    const auto* id = value.find("id");
    if (!value.as_object() || value.as_object()->size() != (cancel ? 2U : 3U) ||
        !id || !id->as_string() || !task_id_ok(*id->as_string())) return Error{0, "Invalid task id or descriptor"};
    TaskOperation result; result.id = *id->as_string();
    if (!cancel) {
        const auto* token = value.find("token");
        if (!token || !token->is_integer() || token->as_integer().value_or(0) <= 0) return Error{0, "Invalid task token"};
        result.token = token->as_integer().value_or(0);
    }
    return result;
}
}  // namespace b3ed::plugins
