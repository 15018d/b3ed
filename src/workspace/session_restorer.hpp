// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Одно восстановление на владельца сессии. Метаданные, резервные тексты,
// документы и Undo готовятся в фоне; UI получает только законченный результат.
#include <atomic>
#include <mutex>
#include <thread>

#include "workspace/buffer.hpp"
#include "workspace/session.hpp"

namespace b3ed {
struct RestoredSession {
    std::optional<Session> session;
    std::vector<std::unique_ptr<Buffer>> buffers;
    std::vector<std::string> changed;
    std::vector<std::string> warnings;
};
class SessionRestorer {
public:
    using Load = std::function<Result<RestoredSession>(const std::filesystem::path&,
                                                       const std::function<bool()>&)>;
    explicit SessionRestorer(std::filesystem::path directory, std::function<void()> wake,
                             Load load = {});
    ~SessionRestorer();
    SessionRestorer(const SessionRestorer&) = delete;
    SessionRestorer& operator=(const SessionRestorer&) = delete;
    SessionRestorer(SessionRestorer&&) = delete;
    SessionRestorer& operator=(SessionRestorer&&) = delete;
    bool ready() const noexcept { return ready_.load(); }
    std::optional<Result<RestoredSession>> take();
    static Result<RestoredSession> load(const std::filesystem::path& directory,
                                        const std::function<bool()>& cancelled);

private:
    std::mutex mutex_;
    std::optional<Result<RestoredSession>> result_;
    std::atomic<bool> ready_{false};
    std::jthread worker_;
};
}  // namespace b3ed
