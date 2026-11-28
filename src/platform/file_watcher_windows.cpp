// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Наблюдение Windows: ReadDirectoryChangesW и один поток IOCP для всех каталогов.
#include <array>
#include <map>
#include <mutex>
#include <thread>

#include "platform/file_watcher.hpp"
#include "platform/windows.hpp"

namespace b3ed::platform {
struct FileWatcher::Impl {
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    struct Watch {
        OVERLAPPED overlap{};
        win::Handle directory;
        std::filesystem::path path;
        alignas(FILE_NOTIFY_INFORMATION) std::array<std::byte, 32768> buffer{};
        bool active = true;
        bool pending = false;
    };
    win::Handle port{CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1)};
    std::mutex mutex;
    std::map<Watch*, std::unique_ptr<Watch>> entries;
    std::vector<FileChange> changes;
    std::function<void()> notify;
    std::jthread worker;
    explicit Impl(std::function<void()> callback) : notify(std::move(callback)) {
        if (port) worker = std::jthread([this] { run(); });
    }
    ~Impl() {
        if (!port) return;
        {
            const std::scoped_lock lock(mutex);
            for (auto& [key, watch] : entries) {
                (void)key;
                watch->active = false;
                if (watch->pending) CancelIoEx(watch->directory.get(), &watch->overlap);
            }
        }
        worker.request_stop();
        PostQueuedCompletionStatus(port.get(), 0, 0, nullptr);
        worker.join();
        // OVERLAPPED остаётся жив до получения каждого completion отменённого I/O.
    }
    static bool arm(Watch& watch) {
        watch.overlap = {};
        watch.pending =
            ReadDirectoryChangesW(watch.directory.get(), watch.buffer.data(),
                                  static_cast<DWORD>(watch.buffer.size()), FALSE,
                                  FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                      FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
                                  nullptr, &watch.overlap, nullptr) != FALSE;
        return watch.pending;
    }
    void run() {
        for (;;) {
            DWORD count = 0;
            ULONG_PTR key = 0;
            OVERLAPPED* overlap = nullptr;
            const BOOL success =
                GetQueuedCompletionStatus(port.get(), &count, &key, &overlap, INFINITE);
            bool signal = false;
            {
                const std::scoped_lock lock(mutex);
                if (overlap) {
                    // NOLINTNEXTLINE(performance-no-int-to-ptr): IOCP возвращает ключ-указатель
                    const auto it = entries.find(reinterpret_cast<Watch*>(key));
                    if (it != entries.end()) {
                        auto& watch = *it->second;
                        watch.pending = false;
                        if (watch.active) {
                            const bool was_empty = changes.empty();
                            if (!success || !count) {
                                changes.push_back({FileChange::Kind::kOverflow, watch.path, {}});
                            } else {
                                DWORD offset = 0;
                                while (offset < count) {
                                    const auto* item =
                                        reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(
                                            watch.buffer.data() + offset);
                                    FileChange::Kind kind = FileChange::Kind::kModified;
                                    if (item->Action == FILE_ACTION_ADDED ||
                                        item->Action == FILE_ACTION_RENAMED_NEW_NAME)
                                        kind = FileChange::Kind::kCreated;
                                    if (item->Action == FILE_ACTION_REMOVED ||
                                        item->Action == FILE_ACTION_RENAMED_OLD_NAME)
                                        kind = FileChange::Kind::kDeleted;
                                    if (changes.size() >= 8192) {
                                        changes.clear();
                                        changes.push_back({FileChange::Kind::kOverflow, {}, {}});
                                        break;
                                    }
                                    changes.push_back({
                                        kind,
                                        watch.path,
                                        win::utf8({
                                            item->FileName,
                                            item->FileNameLength / sizeof(wchar_t),
                                        }),
                                    });
                                    if (!item->NextEntryOffset) break;
                                    offset += item->NextEntryOffset;
                                }
                            }
                            signal = was_empty && !changes.empty();
                            if (!arm(watch)) {
                                watch.active = false;
                                changes.push_back({FileChange::Kind::kOverflow, watch.path, {}});
                            }
                        }
                        if (!watch.active && !watch.pending) entries.erase(it);
                    }
                }
                if (worker.get_stop_token().stop_requested()) {
                    bool pending = false;
                    for (const auto& [id, watch] : entries) {
                        (void)id;
                        pending = pending || watch->pending;
                    }
                    if (!pending) return;
                }
            }
            if (signal && notify) notify();
        }
    }
};
FileWatcher::FileWatcher(std::function<void()> notify)
    : impl_(std::make_unique<Impl>(std::move(notify))) {}
FileWatcher::~FileWatcher() = default;
bool FileWatcher::available() const noexcept {
    return static_cast<bool>(impl_->port);
}
bool FileWatcher::watch(const std::filesystem::path& dir) {
    if (!available()) return false;
    const std::scoped_lock lock(impl_->mutex);
    for (const auto& [id, watch] : impl_->entries) {
        (void)id;
        if (watch->active && watch->path == dir) return true;
    }
    auto watch = std::make_unique<Impl::Watch>();
    watch->path = dir;
    watch->directory.reset(CreateFileW(
        dir.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr));
    if (!watch->directory) return false;
    auto* raw = watch.get();
    if (!CreateIoCompletionPort(watch->directory.get(), impl_->port.get(),
                                reinterpret_cast<ULONG_PTR>(raw), 0))
        return false;
    if (!Impl::arm(*watch)) return false;
    impl_->entries.emplace(raw, std::move(watch));
    return true;
}
void FileWatcher::unwatch(const std::filesystem::path& dir) {
    const std::scoped_lock lock(impl_->mutex);
    for (auto& [id, watch] : impl_->entries) {
        (void)id;
        if (watch->active && watch->path == dir) {
            watch->active = false;
            if (watch->pending) CancelIoEx(watch->directory.get(), &watch->overlap);
        }
    }
}
std::vector<std::filesystem::path> FileWatcher::watched() const {
    const std::scoped_lock lock(impl_->mutex);
    std::vector<std::filesystem::path> result;
    for (const auto& [id, watch] : impl_->entries) {
        (void)id;
        if (watch->active) result.push_back(watch->path);
    }
    return result;
}
std::vector<FileChange> FileWatcher::take_changes() {
    const std::scoped_lock lock(impl_->mutex);
    return std::exchange(impl_->changes, {});
}
}  // namespace b3ed::platform
