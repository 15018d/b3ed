// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/file_verifier.hpp"

#include <algorithm>

#include "platform/fs.hpp"

namespace b3ed {
Result<std::optional<std::string>> FileVerifier::Ticket::result() const {
    if (cancelled_) return Error{0, "File verification cancelled"};
    const std::scoped_lock lock(mutex_);
    return result_;
}
FileVerifier::FileVerifier(std::function<void()> wake, Check check)
    : wake_(std::move(wake)),
      check_(check ? std::move(check) : fs::verified_file_revision),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}
FileVerifier::~FileVerifier() {
    worker_.request_stop();
    {
        const std::scoped_lock lock(mutex_);
        for (const auto& job : pending_) job.ticket->cancel();
    }
    cv_.notify_all();
}
std::shared_ptr<FileVerifier::Ticket> FileVerifier::submit(std::filesystem::path path,
                                                           std::string digest) {
    const std::scoped_lock lock(mutex_);
    std::erase_if(pending_, [](const auto& job) { return job.ticket->cancelled_.load(); });
    if (pending_.size() >= 64) return {};
    auto ticket = std::make_shared<Ticket>();
    pending_.push_back({std::move(path), std::move(digest), ticket});
    cv_.notify_all();
    return ticket;
}
void FileVerifier::run(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        std::optional<Job> job;
        {
            std::unique_lock lock(mutex_);
            if (!cv_.wait(lock, stop, [this] { return !pending_.empty(); })) return;
            job = std::move(pending_.front());
            pending_.pop_front();
        }
        const auto cancelled = [&] {
            return stop.stop_requested() || job->ticket->cancelled_.load();
        };
        if (cancelled()) continue;
        auto result = check_(job->path, job->digest, cancelled);
        {
            const std::scoped_lock lock(job->ticket->mutex_);
            job->ticket->result_ = std::move(result);
            job->ticket->ready_ = true;
        }
        if (!cancelled() && wake_) wake_();
    }
}
}  // namespace b3ed
