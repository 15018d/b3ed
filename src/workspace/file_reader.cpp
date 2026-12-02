// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/file_reader.hpp"

#include <cerrno>
#include <format>

#include "core/line_diff.hpp"

namespace b3ed {
namespace {
constexpr std::size_t kMaxComparisonBytes = 2 * 1024 * 1024;
constexpr std::string_view kComparisonLimit = "Disk comparison supports files up to 2 MiB";

bool exceeds_comparison_limit(const DocumentSnapshot& local, const std::filesystem::path& path) {
    if (local.text.size() > kMaxComparisonBytes) return true;
    std::error_code error;
    const auto bytes = std::filesystem::file_size(path, error);
    // На диске UTF-16 может занимать вдвое больше нормализованного текста.
    return !error && bytes > (2 * kMaxComparisonBytes) + 3;
}

Result<std::string> compare(const DocumentSnapshot& local, const Buffer& disk) {
    const auto fresh = disk.document().save_snapshot();
    if (fresh.text.size() > kMaxComparisonBytes) return Error{0, std::string(kComparisonLimit)};
    std::string diff = "--- On disk\n+++ In editor\n";
    // Различия формата существуют даже при одинаковом нормализованном тексте.
    if (local.line_ending != fresh.line_ending || local.encoding != fresh.encoding || local.bom != fresh.bom)
        diff += std::format("Format on disk: {} {}{}\nFormat in editor: {} {}{}\n",
                            to_string(fresh.encoding), to_string(fresh.line_ending), fresh.bom ? " BOM" : "",
                            to_string(local.encoding), to_string(local.line_ending), local.bom ? " BOM" : "");
    const auto changes = diff_lines(fresh.text.text(), local.text.text(), 512);
    if (changes.empty()) diff += "\nNo text changes\n";
    const auto append_lines = [&](const TextSnapshot& text, std::size_t first, std::size_t count, char prefix) {
        for (std::size_t line = first; line < first + count; ++line) {
            diff += prefix;
            const auto start = text.line_start(line);
            diff += text.substr(start, text.line_end(line) - start);
            diff += '\n';
        }
    };
    for (const auto& change : changes) {
        diff += std::format("\n@@ -{},{} +{},{} @@\n", change.base_line + (change.base_count != 0),
                            change.base_count, change.line + (change.count != 0), change.count);
        append_lines(fresh.text, change.base_line, change.base_count, '-');
        append_lines(local.text, change.line, change.count, '+');
    }
    return diff;
}
}  // namespace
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
                                                       std::optional<Buffer::ReloadSource> reload,
                                                       std::optional<DocumentSnapshot> comparison) {
    const std::scoped_lock lock(mutex_);
    if (pending_.size() >= 64) return {};
    auto ticket = std::make_shared<Ticket>();
    pending_.push_back({std::move(path), std::move(reload), ticket, std::move(comparison)});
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
        auto reply = [&]() -> Result<Reply> {
            if (cancelled()) return Error{ECANCELED, "Loading cancelled"};
            if (job->comparison && exceeds_comparison_limit(*job->comparison, job->path))
                return Error{0, std::string(kComparisonLimit)};
            return read_(job->path, std::move(job->reload), cancelled);
        }();
        if (reply && job->comparison && !cancelled()) {
            auto diff = compare(*job->comparison, *reply->buffer);
            if (diff)
                reply->comparison = std::move(*diff);
            else
                reply = diff.error();
        }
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
