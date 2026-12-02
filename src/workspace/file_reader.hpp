// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Чтение обычных файлов и подготовка Reload в одном работнике. Живые документы
// остаются в UI; очередь ограничена, отмена не ждёт текущего системного вызова.
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "workspace/buffer.hpp"

namespace b3ed {
class FileReader {
public:
    struct Reply {
        std::unique_ptr<Buffer> buffer;
        std::optional<Buffer::ReloadChange> reload;
        std::string comparison = {};
    };
    using Read = std::function<Result<Reply>(const std::filesystem::path&,
                                             std::optional<Buffer::ReloadSource>,
                                             const std::function<bool()>&)>;
    class Ticket {
    public:
        void cancel() noexcept { cancelled_ = true; }
        bool ready() const noexcept { return ready_.load(); }
        std::optional<Result<Reply>> take();

    private:
        friend class FileReader;
        std::atomic<bool> cancelled_{false};
        std::atomic<bool> ready_{false};
        std::mutex mutex_;
        std::optional<Result<Reply>> reply_;
    };
    explicit FileReader(std::function<void()> wake, Read read = {});
    ~FileReader();
    FileReader(const FileReader&) = delete;
    FileReader& operator=(const FileReader&) = delete;
    FileReader(FileReader&&) = delete;
    FileReader& operator=(FileReader&&) = delete;
    std::shared_ptr<Ticket> submit(std::filesystem::path path,
                                   std::optional<Buffer::ReloadSource> reload = std::nullopt,
                                   std::optional<DocumentSnapshot> comparison = std::nullopt);
    static Result<Reply> read(const std::filesystem::path& path,
                              std::optional<Buffer::ReloadSource> reload,
                              const std::function<bool()>& cancelled);

private:
    struct Job {
        std::filesystem::path path;
        std::optional<Buffer::ReloadSource> reload;
        std::shared_ptr<Ticket> ticket;
        std::optional<DocumentSnapshot> comparison;
    };
    void run(const std::stop_token& stop);
    std::function<void()> wake_;
    Read read_;
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::deque<Job> pending_;
    std::jthread worker_;
};
}  // namespace b3ed
