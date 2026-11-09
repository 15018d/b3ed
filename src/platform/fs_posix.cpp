// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <system_error>
#include <utility>

#include "platform/fs.hpp"
#include "platform/fs_internal.hpp"

namespace b3ed::fs {
namespace {

namespace stdfs = std::filesystem;

Error errno_error(int err, std::string_view what, const stdfs::path& path) {
    return Error{err, std::format("{} '{}': {}", what, to_utf8(path),
                                  std::system_category().message(err))};
}

// close(), повторяемый при EINTR нельзя: на Linux дескриптор уже закрыт. Возвращает errno или 0.
int close_fd(int fd) noexcept { return ::close(fd) == 0 || errno == EINTR ? 0 : errno; }

// Текущая umask без её изменения (umask(2) меняет её глобально и не потокобезопасно).
mode_t current_umask() {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.starts_with("Umask:")) return static_cast<mode_t>(std::strtoul(line.c_str() + 6, nullptr, 8));
    }
    return 022;  // нет procfs (не Linux) — типичное значение
}

int fsync_dir(const stdfs::path& dir) noexcept {
    const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);  // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX API
    if (fd < 0) return errno;
    const int err = ::fsync(fd) == 0 ? 0 : errno;
    close_fd(fd);
    // Некоторые ФС не поддерживают fsync каталога — это не ошибка сохранения.
    return err == EINVAL || err == ENOTSUP ? 0 : err;
}

}  // namespace

Result<std::string> read_file(const stdfs::path& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);  // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX API
    if (fd < 0) return errno_error(errno, "cannot open", path);

    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        const int err = errno;
        close_fd(fd);
        return errno_error(err, "cannot stat", path);
    }
    if (S_ISDIR(st.st_mode)) {
        close_fd(fd);
        return errno_error(EISDIR, "cannot open", path);
    }

    // st_size — лишь подсказка: файл может расти, а у /proc-файлов он равен 0.
    std::string data;
    data.resize(st.st_size > 0 ? static_cast<std::size_t>(st.st_size) : 4096);
    std::size_t len = 0;
    for (;;) {
        if (len == data.size()) data.resize(data.size() * 2);
        const ssize_t n = ::read(fd, data.data() + len, data.size() - len);
        if (n < 0) {
            if (errno == EINTR) continue;
            const int err = errno;
            close_fd(fd);
            return errno_error(err, "cannot read", path);
        }
        if (n == 0) break;
        len += static_cast<std::size_t>(n);
    }
    close_fd(fd);
    data.resize(len);
    return data;
}

// ------------------------------------------------------------------ AtomicFile

Result<AtomicFile> AtomicFile::create(const stdfs::path& target) {
    AtomicFile f;

    auto resolved = detail::resolve_write_target(target);
    if (!resolved) return resolved.error();
    f.target_ = std::move(*resolved);

    struct stat st {};
    const bool have_original = ::stat(f.target_.c_str(), &st) == 0;
    if (have_original) {
        if (S_ISDIR(st.st_mode)) return errno_error(EISDIR, "cannot write", f.target_);
        if (::access(f.target_.c_str(), W_OK) != 0) return errno_error(errno, "cannot write", f.target_);
    }

    std::string tmpl =
        (f.target_.parent_path() / ("." + f.target_.filename().string() + ".b3ed-XXXXXX")).string();
    const int fd = ::mkostemp(tmpl.data(), O_CLOEXEC);
    if (fd < 0) return errno_error(errno, "cannot create temporary file in", f.target_.parent_path());
    f.fd_ = fd;
    f.temp_ = tmpl;

    // mkostemp создаёт файл с правами 0600 — выставляем права как у оригинала
    // или как у нового файла с учётом umask.
    const mode_t mode = have_original ? (st.st_mode & 07777) : (0666 & ~current_umask());
    if (::fchmod(fd, mode) != 0) return errno_error(errno, "cannot set permissions on", f.temp_);
    if (have_original && (st.st_uid != ::geteuid() || st.st_gid != ::getegid())) {
        // Сохранить владельца может только root/владелец группы; неудача не критична.
        [[maybe_unused]] const int ignored = ::fchown(fd, st.st_uid, st.st_gid);
    }
    return f;
}

AtomicFile::AtomicFile(AtomicFile&& other) noexcept
    : target_(std::move(other.target_)),
      temp_(std::move(other.temp_)),
      fd_(std::exchange(other.fd_, -1)) {
    other.temp_.clear();
}

AtomicFile& AtomicFile::operator=(AtomicFile&& other) noexcept {
    if (this != &other) {
        abort();
        target_ = std::move(other.target_);
        temp_ = std::move(other.temp_);
        fd_ = std::exchange(other.fd_, -1);
        other.temp_.clear();
    }
    return *this;
}

AtomicFile::~AtomicFile() { abort(); }

void AtomicFile::abort() noexcept {
    if (fd_ >= 0) close_fd(std::exchange(fd_, -1));
    if (!temp_.empty()) {
        ::unlink(temp_.c_str());
        temp_.clear();
    }
}

Status AtomicFile::write(std::string_view data) {
    if (fd_ < 0) return Error{EBADF, "AtomicFile is not open"};
    while (!data.empty()) {
        const ssize_t n = ::write(fd_, data.data(), data.size());
        if (n < 0) {
            if (errno == EINTR) continue;
            return errno_error(errno, "cannot write", temp_);
        }
        data.remove_prefix(static_cast<std::size_t>(n));
    }
    return {};
}

Status AtomicFile::commit() {
    if (fd_ < 0) return Error{EBADF, "AtomicFile is not open"};

    if (::fsync(fd_) != 0) return errno_error(errno, "cannot flush", temp_);
    // Ошибки отложенной записи (NFS, квоты) могут всплыть только в close().
    if (const int err = close_fd(std::exchange(fd_, -1)); err != 0)
        return errno_error(err, "cannot close", temp_);
    if (::rename(temp_.c_str(), target_.c_str()) != 0) return errno_error(errno, "cannot replace", target_);
    temp_.clear();  // временного файла больше нет — он стал целевым

    if (const int err = fsync_dir(target_.parent_path()); err != 0)
        return errno_error(err, "cannot flush directory", target_.parent_path());
    return {};
}

// ---------------------------------------------------------------- FileLock

Result<FileLock> FileLock::try_lock(const stdfs::path& path) {
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);  // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX API
    if (fd < 0) return errno_error(errno, "cannot open lock file", path);
    // flock, а не fcntl-блокировки: те снимаются при закрытии любого дескриптора файла в процессе.
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        const int err = errno;
        (void)close_fd(fd);
        if (err == EWOULDBLOCK) return Error{kLockBusy, std::format("'{}' is locked by another process", to_utf8(path))};
        return errno_error(err, "cannot lock", path);
    }
    FileLock lock;
    lock.fd_ = fd;
    return lock;
}

FileLock::FileLock(FileLock&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

FileLock& FileLock::operator=(FileLock&& other) noexcept {
    if (this != &other) {
        release();
        fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
}

FileLock::~FileLock() { release(); }

void FileLock::release() noexcept {
    if (fd_ >= 0) (void)close_fd(std::exchange(fd_, -1));  // закрытие снимает flock
}

}  // namespace b3ed::fs
