// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/file_saver.hpp"

#include "platform/fs.hpp"

namespace b3ed {
SavedDocument FileSaver::Ticket::result() const {
    const std::scoped_lock lock(mutex_);
    if (!ready_) {
        SavedDocument pending;
        pending.error = Error{0, "Saving is pending"};
        return pending;
    }
    return result_;
}
FileSaver::FileSaver(std::function<void()> wake, Write write)
    : wake_(std::move(wake)),
      write_(write ? std::move(write) : save_document_snapshot),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}
FileSaver::~FileSaver() {
    worker_.request_stop();
    cv_.notify_all();
}
std::shared_ptr<FileSaver::Ticket> FileSaver::submit(DocumentSnapshot snapshot,
                                                     std::filesystem::path path,
                                                     SavePolicy policy) {
    const std::scoped_lock lock(mutex_);
    if (pending_.size() >= 64) return {};
    auto ticket = std::make_shared<Ticket>();
    pending_.push_back({std::move(snapshot), std::move(path), std::move(policy), ticket});
    cv_.notify_all();
    return ticket;
}
void FileSaver::run(const std::stop_token& stop) {
    for (;;) {
        std::optional<Job> job;
        {
            std::unique_lock lock(mutex_);
            if (!cv_.wait(lock, stop, [this] { return !pending_.empty(); })) return;
            job = std::move(pending_.front());
            pending_.pop_front();
        }
        if (!job) continue;
        const auto cancelled = [&] {
            return stop.stop_requested() || job->ticket->cancelled_.load();
        };
        const auto execute = [&]() -> SavedDocument {
            if (cancelled()) {
                SavedDocument result;
                result.error.emplace(Error{fs::kErrorWriteCancelled, "Saving cancelled"});
                return result;
            }
            const SaveOptions options;
            return write_(job->snapshot, job->path, options, job->policy, cancelled);
        };
        auto result = execute();
        {
            const std::scoped_lock lock(job->ticket->mutex_);
            job->ticket->result_ = std::move(result);
            job->ticket->ready_ = true;
        }
        if (wake_) wake_();
    }
}
}  // namespace b3ed
