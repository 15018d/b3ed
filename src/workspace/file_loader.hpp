// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Фоновая загрузка набора существующих файлов. До take() буферы принадлежат
// только потоку; в Workspace их добавляет UI. Новый запрос/отмена не ждут старого I/O.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "workspace/buffer.hpp"

namespace b3ed {

class FileLoader {
public:
    using Buffers = std::vector<std::unique_ptr<Buffer>>;
    struct Ready {
        std::uint64_t sequence;
        Result<Buffers> result;
    };
    enum class WarningPolicy { kReject, kAllow };
    explicit FileLoader(std::function<void()> wake, WarningPolicy warnings = WarningPolicy::kReject);
    FileLoader(const FileLoader&) = delete;
    FileLoader& operator=(const FileLoader&) = delete;
    FileLoader(FileLoader&&) = delete;
    FileLoader& operator=(FileLoader&&) = delete;
    ~FileLoader();

    std::uint64_t submit(std::vector<std::filesystem::path> paths);
    void cancel();
    std::optional<Ready> take();

private:
    struct Job {
        std::uint64_t sequence;
        std::vector<std::filesystem::path> paths;
    };
    Result<Buffers> load(const Job& job, const std::stop_token& stop) const;
    void run(const std::stop_token& stop);

    std::function<void()> wake_;
    WarningPolicy warnings_;
    std::atomic<std::uint64_t> sequence_{0};
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::optional<Job> pending_;
    std::optional<Ready> ready_;
    std::jthread worker_;  // последним: уничтожается до общих данных
};

}  // namespace b3ed
