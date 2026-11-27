// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/file_loader.hpp"

#include "platform/fs.hpp"

namespace b3ed {

FileLoader::FileLoader(std::function<void()> wake, WarningPolicy warnings)
    : wake_(std::move(wake)), warnings_(warnings), worker_([this](const std::stop_token& stop) { run(stop); }) {}

FileLoader::~FileLoader() {
    worker_.request_stop();
    cv_.notify_all();
}

std::uint64_t FileLoader::submit(std::vector<std::filesystem::path> paths) {
    const std::scoped_lock lock(mutex_);
    const auto sequence = ++sequence_;
    pending_ = Job{sequence, std::move(paths)};
    ready_.reset();
    cv_.notify_all();
    return sequence;
}

void FileLoader::cancel() {
    const std::scoped_lock lock(mutex_);
    ++sequence_;
    pending_.reset();
    ready_.reset();
}

std::optional<FileLoader::Ready> FileLoader::take() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(ready_, std::nullopt);
}

Result<FileLoader::Buffers> FileLoader::load(const Job& job, const std::stop_token& stop) const {
    Buffers buffers;
    for (const auto& path : job.paths) {
        if (stop.stop_requested() || sequence_ != job.sequence)
            return Error{0, "Loading cancelled"};
        std::error_code file_error;
        if (!std::filesystem::is_regular_file(path, file_error))
            return Error{0, "Only existing regular files can be edited"};
        const auto before = fs::file_revision(path);
        if (!before) return before.error();
        if (!*before) return Error{0, "A file to edit no longer exists"};
        for (const auto& existing : buffers) {
            std::error_code error;
            if (existing->path() && std::filesystem::equivalent(*existing->path(), path, error))
                return Error{0, "The same file appears under multiple paths"};
        }
        auto buffer = Buffer::open(path, [&] { return stop.stop_requested() || sequence_ != job.sequence; });
        if (!buffer) return buffer.error();
        if (warnings_ == WarningPolicy::kReject && !(*buffer)->load_warning().empty())
            return Error{0, (*buffer)->load_warning()};
        if ((*buffer)->disk_revision() != *before || (*buffer)->changed_on_disk())
            return Error{0, "A file changed while loading"};
        buffers.push_back(std::move(*buffer));
    }
    return buffers;
}

void FileLoader::run(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        std::optional<Job> job;
        {
            std::unique_lock lock(mutex_);
            if (!cv_.wait(lock, stop, [this] { return pending_.has_value(); })) return;
            job = std::exchange(pending_, std::nullopt);
        }
        if (!job) continue;
        auto result = load(*job, stop);
        {
            const std::scoped_lock lock(mutex_);
            if (sequence_ != job->sequence || stop.stop_requested()) continue;
            ready_ = Ready{job->sequence, std::move(result)};
        }
        if (wake_) wake_();
    }
}

}  // namespace b3ed
