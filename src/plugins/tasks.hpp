// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Задачи адресуются токеном хоста и именем в исходном документе.
#include <chrono>
#include <cstddef>
#include "core/json.hpp"

namespace b3ed::plugins {
struct TaskOperation {
    std::string id;
    std::int64_t token = 0;  // ноль — отменить именованную задачу
};
bool task_id_ok(std::string_view id);
Result<TaskOperation> parse_task(const json::Value& value, bool cancel);

// Общий бюджет включает ожидание; watchdog отдельного RPC к этому таймеру не относится.
class TaskSchedule {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds kLifetime{30000};
    static constexpr std::size_t kMaxSteps = 4096;
    explicit TaskSchedule(Clock::time_point now = Clock::now()) : started_(now), ready_(now) {}
    bool expired(Clock::time_point now) const;
    bool runnable(Clock::time_point now) const { return ready_ <= now; }
    Clock::time_point wake_at() const;
    void defer(Clock::time_point now, std::chrono::milliseconds delay);
    void suspend();  // готовность I/O приходит отдельным уведомлением
private:
    Clock::time_point started_;
    Clock::time_point ready_;
    std::size_t steps_ = 0;
};

// Только корректная continuation без действий редактора. Ноль — обычный yield.
Result<std::chrono::milliseconds> parse_task_wait(const json::Value& result);
}  // namespace b3ed::plugins
