// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// HTTP задач: чистый разбор options, приватный помощник и отменяемый владелец.
#include "plugins/io_operation.hpp"
#include "plugins/file_io.hpp"
#include "platform/http.hpp"
#include "platform/owned_process.hpp"

namespace b3ed::plugins {
Result<platform::HttpRequest> parse_http_request(const json::Value& options);
json::Value http_request_value(const platform::HttpRequest& request);
bool valid_http_result(const json::Value& value, std::size_t limit);
int run_http_helper();
class TaskHttp final : public IoOperation {
public:
    static constexpr std::size_t kLimit = 32;
    static Result<std::shared_ptr<TaskHttp>> start(const platform::HttpRequest& request,
        const std::filesystem::path& executable, std::function<void()> wake, std::function<bool()> cancelled = {});
    ~TaskHttp() override;
    TaskHttp(const TaskHttp&) = delete;
    TaskHttp& operator=(const TaskHttp&) = delete;
    TaskHttp(TaskHttp&&) = delete;
    TaskHttp& operator=(TaskHttp&&) = delete;
    bool ready() const override;
    Clock::time_point deadline() const override { return deadline_; }
    json::Value take() override;
private:
    struct State;
    TaskHttp(std::shared_ptr<State> state, Clock::time_point deadline);
    std::shared_ptr<State> state_;
    Clock::time_point deadline_;
};
}  // namespace b3ed::plugins
