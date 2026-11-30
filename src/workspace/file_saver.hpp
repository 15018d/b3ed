// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Один последовательный работник на окно. Снимки не обращаются к Document/UI;
// отмена подтверждается результатом, включая уже состоявшуюся публикацию.
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

#include "workspace/document_file.hpp"

namespace b3ed {
class FileSaver {
public:
    class Ticket {
    public:
        bool ready() const noexcept { return ready_.load(); }
        void cancel() noexcept { cancelled_ = true; }
        SavedDocument result() const;

    private:
        friend class FileSaver;
        std::atomic<bool> ready_{false};
        std::atomic<bool> cancelled_{false};
        mutable std::mutex mutex_;
        SavedDocument result_;
    };
    using Write = std::function<SavedDocument(const DocumentSnapshot&, const std::filesystem::path&,
                                              const SaveOptions&, const SavePolicy&,
                                              const std::function<bool()>&)>;
    explicit FileSaver(std::function<void()> wake, Write write = {});
    ~FileSaver();
    FileSaver(const FileSaver&) = delete;
    FileSaver& operator=(const FileSaver&) = delete;
    FileSaver(FileSaver&&) = delete;
    FileSaver& operator=(FileSaver&&) = delete;
    std::shared_ptr<Ticket> submit(DocumentSnapshot snapshot, std::filesystem::path path,
                                   SavePolicy policy = {});

private:
    struct Job {
        DocumentSnapshot snapshot;
        std::filesystem::path path;
        SavePolicy policy;
        std::shared_ptr<Ticket> ticket;
    };
    void run(const std::stop_token& stop);
    std::function<void()> wake_;
    Write write_;
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::deque<Job> pending_;
    std::jthread worker_;
};
}  // namespace b3ed
