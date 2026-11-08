// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#include "core/log.hpp"
#include "platform/file_watcher.hpp"

namespace b3ed::platform {

struct FileWatcher::Impl {
    std::function<void()> notify;
    int inotify_fd = -1;
    int stop_fd = -1;  // eventfd: разбудить поток при завершении
    mutable std::mutex mutex;
    std::map<int, std::filesystem::path> dirs;  // wd → каталог
    std::vector<FileChange> pending;
    std::thread thread;

    void run() {
        alignas(inotify_event) std::array<char, 16384> buf{};
        std::array<pollfd, 2> fds{pollfd{inotify_fd, POLLIN, 0}, pollfd{stop_fd, POLLIN, 0}};
        for (;;) {
            if (::poll(fds.data(), fds.size(), -1) < 0) {
                if (errno == EINTR) continue;
                B3ED_WARN("file watcher: poll: {}", std::strerror(errno));  // NOLINT(concurrency-mt-unsafe)
                return;
            }
            if ((fds[1].revents & POLLIN) != 0) return;
            const ssize_t n = ::read(inotify_fd, buf.data(), buf.size());
            if (n <= 0) continue;
            bool was_empty = false;
            {
                const std::scoped_lock lock(mutex);
                was_empty = pending.empty();
                for (ssize_t off = 0; off < n;) {
                    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): формат буфера inotify
                    const auto* ev = reinterpret_cast<const inotify_event*>(buf.data() + off);
                    off += static_cast<ssize_t>(sizeof(inotify_event) + ev->len);
                    translate(*ev);
                }
            }
            if (was_empty && notify) notify();  // следующее уведомление — когда заберут эти
        }
    }

    // Под mutex.
    void translate(const inotify_event& ev) {
        if ((ev.mask & IN_Q_OVERFLOW) != 0) {
            pending.push_back({FileChange::Kind::kOverflow, {}, {}});
            return;
        }
        if ((ev.mask & IN_IGNORED) != 0) {  // каталог удалён или снят с наблюдения
            dirs.erase(ev.wd);
            return;
        }
        const auto it = dirs.find(ev.wd);
        if (it == dirs.end()) return;
        const std::string name = ev.len > 0 ? std::string(ev.name) : std::string();
        FileChange::Kind kind = FileChange::Kind::kModified;
        if ((ev.mask & (IN_CREATE | IN_MOVED_TO)) != 0) {
            kind = FileChange::Kind::kCreated;
        } else if ((ev.mask & (IN_DELETE | IN_MOVED_FROM)) != 0) {
            kind = FileChange::Kind::kDeleted;
        } else if ((ev.mask & (IN_DELETE_SELF | IN_MOVE_SELF)) != 0) {
            // Сам каталог исчез: сообщаем как удаление в его родителе.
            pending.push_back({FileChange::Kind::kDeleted, it->second.parent_path(), it->second.filename().string()});
            return;
        }
        pending.push_back({kind, it->second, name});
    }
};

FileWatcher::FileWatcher(std::function<void()> notify) : impl_(std::make_unique<Impl>()) {
    impl_->notify = std::move(notify);
    impl_->inotify_fd = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    impl_->stop_fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (impl_->inotify_fd < 0 || impl_->stop_fd < 0) {
        B3ED_WARN("file watcher unavailable: {}", std::strerror(errno));  // NOLINT(concurrency-mt-unsafe)
        return;
    }
    impl_->thread = std::thread([impl = impl_.get()] { impl->run(); });
}

FileWatcher::~FileWatcher() {
    if (impl_->thread.joinable()) {
        const std::uint64_t one = 1;
        ssize_t written = ::write(impl_->stop_fd, &one, sizeof(one));
        while (written < 0 && errno == EINTR) written = ::write(impl_->stop_fd, &one, sizeof(one));
        if (written == sizeof(one)) {
            impl_->thread.join();
        } else {
            // Поток не разбудить — не ждём его вечно (процесс завершается; ОС закроет дескрипторы).
            B3ED_ERROR("file watcher: cannot stop the thread: {}", std::strerror(errno));  // NOLINT(concurrency-mt-unsafe)
            impl_->thread.detach();
            return;
        }
    }
    if (impl_->inotify_fd >= 0) ::close(impl_->inotify_fd);
    if (impl_->stop_fd >= 0) ::close(impl_->stop_fd);
}

bool FileWatcher::available() const noexcept { return impl_->thread.joinable(); }

bool FileWatcher::watch(const std::filesystem::path& dir) {
    if (!available()) return false;
    const std::scoped_lock lock(impl_->mutex);
    for (const auto& [wd, path] : impl_->dirs)
        if (path == dir) return true;
    constexpr std::uint32_t kMask = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE |
                                    IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR;
    const int wd = ::inotify_add_watch(impl_->inotify_fd, dir.c_str(), kMask);
    if (wd < 0) {
        if (errno == ENOSPC) B3ED_WARN("file watcher: inotify watch limit reached (fs.inotify.max_user_watches)");
        return false;
    }
    impl_->dirs[wd] = dir;
    return true;
}

void FileWatcher::unwatch(const std::filesystem::path& dir) {
    if (!available()) return;
    const std::scoped_lock lock(impl_->mutex);
    for (auto it = impl_->dirs.begin(); it != impl_->dirs.end(); ++it) {
        if (it->second == dir) {
            ::inotify_rm_watch(impl_->inotify_fd, it->first);
            impl_->dirs.erase(it);
            return;
        }
    }
}

std::vector<std::filesystem::path> FileWatcher::watched() const {
    const std::scoped_lock lock(impl_->mutex);
    std::vector<std::filesystem::path> out;
    out.reserve(impl_->dirs.size());
    for (const auto& kv : impl_->dirs) out.push_back(kv.second);
    return out;
}

std::vector<FileChange> FileWatcher::take_changes() {
    const std::scoped_lock lock(impl_->mutex);
    return std::exchange(impl_->pending, {});
}

}  // namespace b3ed::platform
