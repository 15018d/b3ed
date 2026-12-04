// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/file_index.hpp"

#include <algorithm>
#include <utility>

#include "core/log.hpp"
#include "platform/fs.hpp"
#include "workspace/ignore_files.hpp"

namespace b3ed {

std::vector<std::string> FileIndex::scan(const std::filesystem::path& root, const FileFilter& filter,
                                         const std::atomic<bool>& cancelled, bool& truncated) {
    std::vector<std::string> out;
    truncated = false;
    // Обход в ширину своей очередью: исключённые каталоги не открываются вовсе.
    struct Directory {
        std::filesystem::path path;
        std::string prefix;
        IgnoreFiles::Scope rules;
    };
    IgnoreFiles ignores([&] { return cancelled.load(std::memory_order_relaxed); });
    std::vector<Directory> dirs{
        {
            root,
            {},
            filter.respect_gitignore ? ignores.enter(root) : IgnoreFiles::Scope{},
        },
    };
    for (std::size_t next = 0; next < dirs.size(); ++next) {
        if (cancelled.load(std::memory_order_relaxed)) return {};
        const auto [dir, prefix, rules] = dirs[next];
        std::error_code ec;
        std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec);
        if (ec) continue;
        for (const std::filesystem::directory_iterator end; it != end; it.increment(ec)) {
            if (ec) break;
            if (cancelled.load(std::memory_order_relaxed)) return {};
            std::error_code type_ec;
            const bool is_link = it->is_symlink(type_ec);
            const bool is_dir = it->is_directory(type_ec);
            if (type_ec) continue;
            std::string name = fs::to_utf8(it->path().filename());
            if (filter.excluded(name, is_dir)) continue;
            if (filter.respect_gitignore && ignores.excluded(rules, it->path(), is_dir)) continue;
            std::string rel;
            if (prefix.empty()) {
                rel = std::move(name);
            } else {
                rel.reserve(prefix.size() + 1 + name.size());
                rel.append(prefix).append(1, '/').append(name);
            }
            if (is_dir) {
                if (!is_link)
                    dirs.push_back({
                        it->path(),
                        std::move(rel),
                        filter.respect_gitignore ? ignores.enter(it->path(), rules)
                                                 : IgnoreFiles::Scope{},
                    });  // ссылки на каталоги — возможный цикл
                continue;
            }
            out.push_back(std::move(rel));
            if (out.size() >= kMaxFiles) {
                truncated = true;
                std::ranges::sort(out);
                return out;
            }
        }
    }
    std::ranges::sort(out);
    return out;
}

FileIndex::FileIndex(std::function<void()> notify, Scan scanner)
    : notify_(std::move(notify)),
      scan_(scanner ? std::move(scanner) : FileIndex::scan) {}
FileIndex::~FileIndex() {
    cancel();
    worker_.request_stop();
    cv_.notify_all();
}
void FileIndex::cancel() {
    if (cancelled_) cancelled_->store(true);
    ++generation_;
    scanning_ = false;
    const std::scoped_lock lock(mutex_);
    pending_.reset();
    ready_.reset();
}

void FileIndex::rebuild(const std::filesystem::path& root, const FileFilter& filter) {
    cancel();
    root_ = root;
    // Опубликованные пути и признак усечения относятся только к прежнему обходу.
    files_.clear();
    truncated_ = false;
    if (root.empty()) return;
    scanning_ = true;
    cancelled_ = std::make_shared<std::atomic<bool>>(false);
    {
        const std::scoped_lock lock(mutex_);
        pending_ = Job{root, filter, generation_, cancelled_};
    }
    if (!worker_.joinable()) {
        worker_ = std::jthread([this](const std::stop_token& stop) { work(stop); });
        B3ED_DEBUG("file index: worker started");
    }
    cv_.notify_one();
}

void FileIndex::work(const std::stop_token& stop) {
    for (;;) {
        std::optional<Job> job;
        {
            std::unique_lock lock(mutex_);
            if (!cv_.wait(lock, stop, [this] { return pending_.has_value(); })) return;
            job = std::exchange(pending_, std::nullopt);
        }
        if (!job || job->cancelled->load() || stop.stop_requested()) continue;
        bool truncated = false;
        auto files = scan_(job->root, job->filter, *job->cancelled, truncated);
        if (job->cancelled->load() || stop.stop_requested()) continue;
        {
            const std::scoped_lock lock(mutex_);
            if (job->cancelled->load()) continue;
            ready_ = Result{job->generation, std::move(files), truncated};
        }
        if (notify_) notify_();
    }
}

bool FileIndex::poll() {
    std::optional<Result> r;
    {
        const std::scoped_lock lock(mutex_);
        r = std::exchange(ready_, std::nullopt);
    }
    if (!r || r->generation != generation_) return false;  // устаревший обход
    files_ = std::move(r->files);
    truncated_ = r->truncated;
    scanning_ = false;
    return true;
}

}  // namespace b3ed
