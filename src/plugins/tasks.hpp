// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Задачи адресуются токеном хоста и именем в исходном документе.
#include "core/json.hpp"

namespace b3ed::plugins {
struct TaskOperation {
    std::string id;
    std::int64_t token = 0;  // ноль — отменить именованную задачу
};
bool task_id_ok(std::string_view id);
Result<TaskOperation> parse_task(const json::Value& value, bool cancel);
}  // namespace b3ed::plugins
