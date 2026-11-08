// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/file_index.hpp"

#include <algorithm>
#include <utility>

#include "platform/fs.hpp"

namespace b3ed {

std::vector<std::string> FileIndex::scan(const std::filesystem::path& root, const FileFilter& filter,
                                         const std::atomic<bool>& cancelled, bool& truncated) {
    std::vector<std::string> out;
    truncated = false;
    // Обход в ширину своей очередью: исключённые каталоги не открываются вовсе.
    std::vector<std::pair<std::filesystem::path, std::string>> dirs{{root, std::string()}};
    for (std::size_t next = 0; next < dirs.size(); ++next) {
        if (cancelled.load(std::memory_order_relaxed)) return {};
        const auto [dir, prefix] = dirs[next];
        std::error_code ec;
        std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec);
        if (ec) continue;
        for (const std::filesystem::directory_iterator end; it != end; it.increment(ec)) {
            if (ec) break;
            std::error_code type_ec;
            const bool is_link = it->is_symlink(type_ec);
            const bool is_dir = it->is_directory(type_ec);
            if (type_ec) continue;
            std::string name = fs::to_utf8(it->path().filename());
            if (filter.excluded(name, is_dir)) continue;
            std::string rel;
            if (prefix.empty()) {
                rel = std::move(name);
            } else {
                rel.reserve(prefix.size() + 1 + name.size());
                rel.append(prefix).append(1, '/').append(name);
            }
            if (is_dir) {
                if (!is_link) dirs.emplace_back(it->path(), std::move(rel));  // ссылки на каталоги — возможный цикл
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

void FileIndex::cancel() {
    if (cancelled_) cancelled_->store(true);
    if (worker_.joinable()) worker_.join();
    worker_ = {};
}

void FileIndex::rebuild(const std::filesystem::path& root, const FileFilter& filter) {
    cancel();
    root_ = root;
    const std::uint64_t generation = ++generation_;
    if (root.empty()) {
        files_.clear();
        scanning_ = false;
        truncated_ = false;
        return;
    }
    scanning_ = true;
    cancelled_ = std::make_shared<std::atomic<bool>>(false);
    worker_ = std::jthread([this, root, filter, generation, cancelled = cancelled_] {
        bool truncated = false;
        auto files = scan(root, filter, *cancelled, truncated);
        if (cancelled->load()) return;
        {
            const std::scoped_lock lock(mutex_);
            ready_ = Result{generation, std::move(files), truncated};
        }
        if (notify_) notify_();
    });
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
