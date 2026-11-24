// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Запись доверенных задач: ограниченные фоновые операции с кооперативной отменой.
#include "plugins/io_operation.hpp"
#include "plugins/file_io.hpp"
#include <optional>

namespace b3ed::plugins {
struct WriteRequest {
    std::filesystem::path path;
    std::string text;
    std::optional<std::string> expected_text;
    std::chrono::milliseconds timeout{5000};
};
Result<WriteRequest> parse_write_request(const json::Value& options, bool replace);
json::Value write_operation_value(const WriteRequest& request);
Result<WriteRequest> parse_write_operation(const json::Value& value);
json::Value write_error(std::string code, std::string message, std::string publication = "none", int system_code = 0);
bool valid_write_result(const json::Value& value);

class FileWrite final : public IoOperation {
public:
    static constexpr std::size_t kLimit = 32;
    static Result<std::shared_ptr<FileWrite>> start(const WriteRequest& request, std::function<void()> wake,
        std::function<bool()> cancelled = {});
    ~FileWrite() override;
    FileWrite(const FileWrite&) = delete;
    FileWrite& operator=(const FileWrite&) = delete;
    FileWrite(FileWrite&&) = delete;
    FileWrite& operator=(FileWrite&&) = delete;
    bool ready() const override;
    Clock::time_point deadline() const override { return deadline_; }
    json::Value take() override;
private:
    struct State;
    FileWrite(std::shared_ptr<State> state, Clock::time_point deadline);
    std::shared_ptr<State> state_;
    Clock::time_point deadline_;
};
}  // namespace b3ed::plugins
