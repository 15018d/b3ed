// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Чтение для доверенных задач: чистая проверка запроса, отдельный процесс и безопасное пробуждение.
#include "plugins/io_operation.hpp"
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include "core/json.hpp"
#include "platform/process.hpp"

namespace b3ed::plugins {
inline constexpr std::size_t kMaxReadBytes = std::size_t{1} << 20U;
struct ReadRequest {
    std::filesystem::path path;
    std::size_t max_bytes = kMaxReadBytes;
    std::chrono::milliseconds timeout{5000};
};
Result<ReadRequest> parse_read_request(const json::Value& options);
json::Value read_request_value(const ReadRequest& request);
json::Value read_error(std::string code, std::string message, int system_code = 0);
bool valid_read_result(const json::Value& value, std::size_t limit);
json::Value read_text_file(const ReadRequest& request);  // только в дочернем процессе
int run_file_reader(std::string_view path, std::string_view limit);

// close() синхронизируется с последним уведомлением: callback никогда не обращается
// к уничтоженному сервису. Вызов уведомления не держит мьютекс результата I/O.
class ReadWake {
public:
    explicit ReadWake(std::function<void()> notify) : notify_(std::move(notify)) {}
    void notify();
    void close();
private:
    std::mutex mutex_;
    std::function<void()> notify_;
};

class FileRead final : public IoOperation {
public:
    static Result<std::shared_ptr<FileRead>> start(const std::filesystem::path& executable,
        const ReadRequest& request, const std::function<void()>& wake);
    bool ready() const override;
    Clock::time_point deadline() const override { return deadline_; }
    json::Value take() override;
private:
    struct State;
    FileRead(std::shared_ptr<State> state, std::unique_ptr<platform::BackgroundProcess> process,
             ReadRequest request, Clock::time_point deadline);
    std::shared_ptr<State> state_;
    std::unique_ptr<platform::BackgroundProcess> process_;
    ReadRequest request_;
    Clock::time_point deadline_;
};
}  // namespace b3ed::plugins
