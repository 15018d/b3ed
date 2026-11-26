// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// kqueue сообщает об inode, а не об имени: изменения состава каталога разбираем
// сравнением снимков, записи существующих файлов — отдельными EVFILT_VNODE.
#include <fcntl.h>
#include <sys/event.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#include "core/log.hpp"
#include "platform/file_watcher.hpp"

// EV_SET и open — системный ABI kqueue/POSIX.
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg,cppcoreguidelines-pro-type-reinterpret-cast)
namespace b3ed::platform {
namespace {
namespace stdfs = std::filesystem;
constexpr std::size_t kPendingLimit = 4096;
constexpr unsigned kRemovedNotes = NOTE_DELETE | NOTE_RENAME | NOTE_REVOKE;
constexpr unsigned kModifiedNotes = NOTE_WRITE | NOTE_EXTEND | NOTE_CLOSE_WRITE | NOTE_ATTRIB;
constexpr unsigned kDirectoryNotes = NOTE_WRITE | NOTE_EXTEND | NOTE_LINK | kRemovedNotes;
constexpr unsigned kFileNotes = NOTE_ATTRIB | NOTE_CLOSE_WRITE | kRemovedNotes;

bool same_inode(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino &&
           (a.st_mode & S_IFMT) == (b.st_mode & S_IFMT);
}
bool same_revision(const struct stat& a, const struct stat& b) {
    return same_inode(a, b) && a.st_mode == b.st_mode && a.st_size == b.st_size &&
           a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec &&
           a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}
}  // namespace

struct FileWatcher::Impl {
    struct Entry {
        struct stat info{};
        int fd = -1;
    };
    struct Directory {
        int fd = -1;
        std::map<std::string, Entry> entries;
    };
    struct Subscription {
        stdfs::path dir;
        std::string name;  // пусто — сам каталог
        std::uintptr_t generation;
    };
    std::function<void()> notify;
    int queue = -1;
    mutable std::mutex mutex;
    std::map<stdfs::path, Directory> dirs;
    std::map<int, Subscription> subscriptions;
    std::uintptr_t generation = 0;
    std::size_t descriptor_budget = 8192;
    std::vector<FileChange> pending;
    std::atomic<bool> stopping{false};
    std::atomic<bool> running{false};
    std::thread thread;

    bool subscribe(int fd, const stdfs::path& dir, const std::string& name) {
        // Оставляем fd редактору: сохранение и запуск программ должны работать
        // также после роста наблюдаемого каталога до системного лимита.
        if (subscriptions.size() >= descriptor_budget) {
            errno = EMFILE;
            return false;
        }
        const auto token = ++generation;
        // udata передаёт непрозрачный номер поколения; его никогда не разыменовываем.
        // NOLINTNEXTLINE(performance-no-int-to-ptr): ABI kqueue
        void* const data = reinterpret_cast<void*>(token);
        struct kevent event{};
        EV_SET(&event, static_cast<std::uintptr_t>(fd), EVFILT_VNODE, EV_ADD | EV_CLEAR,
               name.empty() ? kDirectoryNotes : kFileNotes, 0, data);
        if (::kevent(queue, &event, 1, nullptr, 0, nullptr) != 0) return false;
        subscriptions.emplace(fd, Subscription{dir, name, token});
        return true;
    }
    void close_watch(int fd) {
        if (fd < 0) return;
        subscriptions.erase(fd);
        ::close(fd);  // закрытие fd также удаляет фильтр из kqueue
    }
    void remove(const stdfs::path& dir) {
        const auto it = dirs.find(dir);
        if (it == dirs.end()) return;
        for (const auto& [name, entry] : it->second.entries) {
            (void)name;
            close_watch(entry.fd);
        }
        close_watch(it->second.fd);
        dirs.erase(it);
    }
    void append(FileChange::Kind kind, const stdfs::path& dir, const std::string& name) {
        if (kind == FileChange::Kind::kOverflow) {
            pending = {{kind, {}, {}}};
            return;
        }
        if (!pending.empty() && pending.front().kind == FileChange::Kind::kOverflow) return;
        if (pending.size() == kPendingLimit) {
            pending = {{FileChange::Kind::kOverflow, {}, {}}};
            return;
        }
        pending.push_back({kind, dir, name});
    }
    // Только под mutex. Сначала собираем целый снимок: ошибка чтения не превращается
    // в ложное удаление файлов. Каталоги и специальные файлы не открываем как данные.
    bool scan(const stdfs::path& path, Directory& dir, bool initial) {
        std::map<std::string, Entry> next;
        std::error_code error;
        const stdfs::directory_iterator end;
        for (stdfs::directory_iterator it(path, error); !error && it != end; it.increment(error)) {
            struct stat info{};
            const auto name = it->path().filename().string();
            if (::fstatat(dir.fd, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) == 0) {
                next.emplace(name, Entry{info, -1});
            } else if (errno != ENOENT) {
                return false;
            }
        }
        if (error) return false;
        for (const auto& [name, entry] : dir.entries) {
            const auto found = next.find(name);
            if (found == next.end() || !same_inode(entry.info, found->second.info)) {
                append(FileChange::Kind::kDeleted, path, name);
                close_watch(entry.fd);
            } else {
                found->second.fd = entry.fd;
                if (!same_revision(entry.info, found->second.info))
                    append(FileChange::Kind::kModified, path, name);
            }
        }
        bool complete = true;
        for (auto& [name, entry] : next) {
            const auto old = dir.entries.find(name);
            if (!initial &&
                (old == dir.entries.end() || !same_inode(old->second.info, entry.info))) {
                append(FileChange::Kind::kCreated, path, name);
                // Между созданием файла и подпиской он уже мог быть записан/закрыт.
                if (S_ISREG(entry.info.st_mode)) append(FileChange::Kind::kModified, path, name);
            }
            if (!S_ISREG(entry.info.st_mode) || entry.fd >= 0) continue;
            const int fd =
                ::openat(dir.fd, name.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
            struct stat opened{};
            if (fd >= 0 && ::fstat(fd, &opened) == 0 && same_inode(opened, entry.info) &&
                subscribe(fd, path, name)) {
                entry.fd = fd;
                // Запись могла пройти после lstat, но до регистрации фильтра.
                if (::fstat(fd, &opened) != 0) {
                    complete = false;
                    continue;
                }
                if (!initial && !same_revision(opened, entry.info))
                    append(FileChange::Kind::kModified, path, name);
                entry.info = opened;
            } else {
                if (fd >= 0) ::close(fd);
                complete = false;
            }
        }
        dir.entries = std::move(next);
        return complete;
    }
    void run() {
        std::array<struct kevent, 128> events{};
        while (!stopping) {
            const int count = ::kevent(queue, nullptr, 0, events.data(),
                                       static_cast<int>(events.size()), nullptr);
            if (count < 0) {
                if (errno == EINTR) continue;
                B3ED_WARN("file watcher: kevent failed ({})", errno);
                running = false;
                return;
            }
            bool notify_now = false;
            {
                const std::scoped_lock lock(mutex);
                const bool was_empty = pending.empty();
                std::set<stdfs::path> dirty;
                std::set<stdfs::path> removed;
                for (int i = 0; i < count; ++i) {
                    const auto& event = events[static_cast<std::size_t>(i)];
                    if (event.filter == EVFILT_USER) continue;
                    const auto found = subscriptions.find(static_cast<int>(event.ident));
                    if (found == subscriptions.end() ||
                        reinterpret_cast<std::uintptr_t>(event.udata) != found->second.generation)
                        continue;
                    const auto& subscription = found->second;
                    if ((event.flags & EV_ERROR) != 0) append(FileChange::Kind::kOverflow, {}, {});
                    if (subscription.name.empty() && (event.fflags & kRemovedNotes) != 0) {
                        append(FileChange::Kind::kDeleted, subscription.dir.parent_path(),
                               subscription.dir.filename().string());
                        removed.insert(subscription.dir);
                    } else if (subscription.name.empty()) {
                        dirty.insert(subscription.dir);
                    } else {
                        if ((event.fflags & kModifiedNotes) != 0)
                            append(FileChange::Kind::kModified, subscription.dir,
                                   subscription.name);
                        if ((event.fflags & kRemovedNotes) != 0) {
                            dirty.insert(subscription.dir);
                        } else {
                            // Запись в существующий inode не меняет состав каталога.
                            // Не перечитываем тысячи соседних имён на каждое сохранение.
                            const auto dir = dirs.find(subscription.dir);
                            if (dir != dirs.end()) {
                                const auto entry = dir->second.entries.find(subscription.name);
                                if (entry != dir->second.entries.end() &&
                                    ::fstat(entry->second.fd, &entry->second.info) != 0)
                                    append(FileChange::Kind::kOverflow, {}, {});
                            }
                        }
                    }
                }
                for (const auto& dir : removed) remove(dir);
                for (const auto& path : dirty) {
                    const auto found = dirs.find(path);
                    if (found != dirs.end() && !scan(path, found->second, false)) {
                        // Лимит fd/прав: сохраняем каталог, но явно просим полную сверку.
                        append(FileChange::Kind::kOverflow, {}, {});
                    }
                }
                notify_now = was_empty && !pending.empty();
            }
            if (notify_now && notify) notify();
        }
        running = false;
    }
};

FileWatcher::FileWatcher(std::function<void()> notify) : impl_(std::make_unique<Impl>()) {
    impl_->notify = std::move(notify);
    struct rlimit limit{};
    if (::getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur != RLIM_INFINITY)
        impl_->descriptor_budget =
            static_cast<std::size_t>(std::min<rlim_t>(8192, limit.rlim_cur / 2));
    // kqueuex устанавливает CLOEXEC атомарно: fd не утекает при параллельном spawn.
    impl_->queue = ::kqueuex(KQUEUE_CLOEXEC);
    if (impl_->queue < 0) return;
    struct kevent event{};
    EV_SET(&event, 0, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
    if (::kevent(impl_->queue, &event, 1, nullptr, 0, nullptr) != 0) return;
    impl_->running = true;
    impl_->thread = std::thread([impl = impl_.get()] { impl->run(); });
}
FileWatcher::~FileWatcher() {
    impl_->stopping = true;
    if (impl_->thread.joinable()) {
        struct kevent event{};
        EV_SET(&event, 0, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
        int result = ::kevent(impl_->queue, &event, 1, nullptr, 0, nullptr);
        while (result < 0 && errno == EINTR)
            result = ::kevent(impl_->queue, &event, 1, nullptr, 0, nullptr);
        impl_->thread.join();
    }
    while (!impl_->dirs.empty()) impl_->remove(impl_->dirs.begin()->first);
    if (impl_->queue >= 0) ::close(impl_->queue);
}
bool FileWatcher::available() const noexcept {
    return impl_->running;
}
bool FileWatcher::watch(const stdfs::path& dir) {
    if (!available()) return false;
    const std::scoped_lock lock(impl_->mutex);
    if (impl_->dirs.contains(dir)) return true;
    const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return false;
    if (!impl_->subscribe(fd, dir, {})) {
        ::close(fd);
        return false;
    }
    auto& watched = impl_->dirs[dir];
    watched.fd = fd;
    if (impl_->scan(dir, watched, true)) return true;
    B3ED_WARN("file watcher: cannot watch all entries in '{}' (permissions or descriptor limit)",
              dir.string());
    impl_->remove(dir);
    return false;
}
void FileWatcher::unwatch(const stdfs::path& dir) {
    const std::scoped_lock lock(impl_->mutex);
    impl_->remove(dir);
}
std::vector<stdfs::path> FileWatcher::watched() const {
    const std::scoped_lock lock(impl_->mutex);
    std::vector<stdfs::path> result;
    for (const auto& [path, dir] : impl_->dirs) {
        (void)dir;
        result.push_back(path);
    }
    return result;
}
std::vector<FileChange> FileWatcher::take_changes() {
    const std::scoped_lock lock(impl_->mutex);
    return std::exchange(impl_->pending, {});
}
}  // namespace b3ed::platform
// NOLINTEND(cppcoreguidelines-pro-type-vararg,cppcoreguidelines-pro-type-reinterpret-cast)
