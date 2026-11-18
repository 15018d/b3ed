// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Доверенные процессы Lua-задач: проверенный argv, ограниченный вывод и отменяемое владение.
#include "plugins/file_io.hpp"
#include "platform/owned_process.hpp"

namespace b3ed::plugins {
struct ProcessRequest {
    platform::ProcessOptions process;
    std::string input;
    std::size_t max_output_bytes = 262144;
    std::chrono::milliseconds timeout{5000};
};
Result<ProcessRequest> parse_process_request(const json::Value& options);
json::Value process_request_value(const ProcessRequest& request);
json::Value process_error(std::string code, std::string message, int system_code = 0);
bool valid_process_result(const json::Value& value, std::size_t limit);

class TaskProcess {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::size_t kLimit = 32;
    static Result<std::shared_ptr<TaskProcess>> start(const ProcessRequest& request, std::function<void()> wake,
        std::function<bool()> cancelled = {});
    ~TaskProcess();
    TaskProcess(const TaskProcess&) = delete;
    TaskProcess& operator=(const TaskProcess&) = delete;
    TaskProcess(TaskProcess&&) = delete;
    TaskProcess& operator=(TaskProcess&&) = delete;
    bool ready() const;
    Clock::time_point deadline() const { return deadline_; }
    json::Value take();
private:
    struct State;
    TaskProcess(std::shared_ptr<State> state, Clock::time_point deadline);
    std::shared_ptr<State> state_;
    Clock::time_point deadline_;
};
}  // namespace b3ed::plugins
