// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Ограниченная очередь фоновых сверок. Поток не обращается к Buffer/UI;
// ticket переживает закрытие вкладки, отмена проверяется между кусками чтения.
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include "core/result.hpp"

namespace b3ed {
class FileVerifier {
public:
    class Ticket {
    public:
        bool ready() const noexcept { return ready_.load() || cancelled_.load(); }
        void cancel() noexcept { cancelled_ = true; }
        Result<std::optional<std::string>> result() const;

    private:
        friend class FileVerifier;
        std::atomic<bool> ready_{false};
        std::atomic<bool> cancelled_{false};
        mutable std::mutex mutex_;
        Result<std::optional<std::string>> result_{Error{0, "Verification is pending"}};
    };
    using Check = std::function<Result<std::optional<std::string>>(
        const std::filesystem::path&, std::string_view, const std::function<bool()>&)>;
    explicit FileVerifier(std::function<void()> wake, Check check = {});
    FileVerifier(const FileVerifier&) = delete;
    FileVerifier& operator=(const FileVerifier&) = delete;
    FileVerifier(FileVerifier&&) = delete;
    FileVerifier& operator=(FileVerifier&&) = delete;
    ~FileVerifier();
    std::shared_ptr<Ticket> submit(std::filesystem::path path, std::string digest);

private:
    struct Job {
        std::filesystem::path path;
        std::string digest;
        std::shared_ptr<Ticket> ticket;
    };
    void run(const std::stop_token& stop);
    std::function<void()> wake_;
    Check check_;
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::deque<Job> pending_;
    std::jthread worker_;
};
}  // namespace b3ed
