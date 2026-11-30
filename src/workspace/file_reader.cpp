// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/file_reader.hpp"

#include <cerrno>

namespace b3ed {
std::optional<Result<FileReader::Reply>> FileReader::Ticket::take() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(reply_, std::nullopt);
}
FileReader::FileReader(std::function<void()> wake, Read read)
    : wake_(std::move(wake)),
      read_(read ? std::move(read) : FileReader::read),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}
FileReader::~FileReader() {
    worker_.request_stop();
    cv_.notify_all();
}
std::shared_ptr<FileReader::Ticket> FileReader::submit(std::filesystem::path path,
                                                       std::optional<Buffer::ReloadSource> reload) {
    const std::scoped_lock lock(mutex_);
    if (pending_.size() >= 64) return {};
    auto ticket = std::make_shared<Ticket>();
    pending_.push_back({std::move(path), std::move(reload), ticket});
    cv_.notify_all();
    return ticket;
}
Result<FileReader::Reply> FileReader::read(const std::filesystem::path& path,
                                           std::optional<Buffer::ReloadSource> reload,
                                           const std::function<bool()>& cancelled) {
    auto buffer = Buffer::open(path, cancelled);
    if (!buffer) return buffer.error();
    std::optional<Buffer::ReloadChange> change;
    if (reload) {
        auto prepared = Buffer::prepare_reload(std::move(*reload), **buffer, cancelled);
        if (!prepared) return prepared.error();
        change = std::move(*prepared);
    }
    return Reply{std::move(*buffer), std::move(change)};
}
void FileReader::run(const std::stop_token& stop) {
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
        auto reply = cancelled() ? Result<Reply>(Error{ECANCELED, "Loading cancelled"})
                                 : read_(job->path, std::move(job->reload), cancelled);
        if (cancelled()) reply = Error{ECANCELED, "Loading cancelled"};
        {
            const std::scoped_lock lock(job->ticket->mutex_);
            job->ticket->reply_.emplace(std::move(reply));
            job->ticket->ready_ = true;
        }
        if (wake_) wake_();
    }
}
}  // namespace b3ed
