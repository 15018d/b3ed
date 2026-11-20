// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/tasks.hpp"
#include <algorithm>
#include <optional>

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

bool TaskSchedule::expired(Clock::time_point now) const {
    return now - started_ >= kLifetime || steps_ >= kMaxSteps;
}
TaskSchedule::Clock::time_point TaskSchedule::wake_at() const {
    return std::min(ready_, started_ + kLifetime);
}
void TaskSchedule::defer(Clock::time_point now, std::chrono::milliseconds delay) {
    ++steps_;
    ready_ = now + delay;
}
void TaskSchedule::suspend() { ++steps_; ready_ = Clock::time_point::max(); }
Result<std::chrono::milliseconds> parse_task_wait(const json::Value& result) {
    const auto* ok = result.find("ok");
    const auto* pending = result.find("task_pending");
    const auto* effects = result.find("effects");
    if (!ok || ok->as_bool() != true || !pending || pending->as_bool() != true ||
        !effects || !effects->as_array() || !effects->as_array()->empty())
        return Error{0, "Invalid task continuation"};
    const auto* wait = result.find("task_wait_ms");
    const auto continuations = static_cast<int>(wait != nullptr) + static_cast<int>(result.find("task_read_file") != nullptr) +
        static_cast<int>(result.find("task_write_file") != nullptr) + static_cast<int>(result.find("task_run_process") != nullptr) +
        static_cast<int>(result.find("task_http_request") != nullptr);
    if (continuations > 1) return Error{0, "Conflicting task continuations"};
    if (!wait) return std::chrono::milliseconds{0};
    const auto duration = wait->is_integer() ? wait->as_integer() : std::nullopt;
    if (!duration || *duration < 1 || *duration > TaskSchedule::kLifetime.count())
        return Error{0, "Invalid task wait duration"};
    return std::chrono::milliseconds{*duration};
}
}  // namespace b3ed::plugins
