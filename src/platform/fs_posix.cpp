// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <fcntl.h>
#include <sys/file.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __FreeBSD__
#include <sys/sysctl.h>
#endif

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <format>
#include <fstream>
#include <system_error>
#include <utility>

#include "platform/content_digest.hpp"
#include "platform/fs.hpp"
#include "platform/fs_internal.hpp"

namespace b3ed::fs {

Result<std::filesystem::path> executable_path() {
    std::string buffer(32768, '\0');
#ifdef __FreeBSD__
    const std::array mib{CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    auto size = buffer.size();
    if (::sysctl(mib.data(), static_cast<unsigned>(mib.size()), buffer.data(), &size, nullptr, 0) != 0 || size < 2)
        return Error{errno, "Cannot locate the editor executable"};
    buffer.resize(size - 1);  // sysctl возвращает строку вместе с завершающим нулём
#else
    const auto size = ::readlink("/proc/self/exe", buffer.data(), buffer.size());
    if (size < 0 || static_cast<std::size_t>(size) == buffer.size()) return Error{0, "Cannot locate the editor executable"};
    buffer.resize(static_cast<std::size_t>(size));
#endif
    return from_utf8(buffer);
}
namespace {

namespace stdfs = std::filesystem;

Error errno_error(int err, std::string_view what, const stdfs::path& path) {
    return Error{err, std::format("{} '{}': {}", what, to_utf8(path),
                                  std::system_category().message(err))};
}

// close(), повторяемый при EINTR нельзя: на Linux дескриптор уже закрыт. Возвращает errno или 0.
int close_fd(int fd) noexcept { return ::close(fd) == 0 || errno == EINTR ? 0 : errno; }

// Текущая umask без её изменения (umask(2) меняет её глобально и не потокобезопасно).
Result<mode_t> current_umask() {
#ifdef __FreeBSD__
    const std::array mib{CTL_KERN, KERN_PROC, KERN_PROC_UMASK, 0};
    unsigned short mask = 022;
    auto size = sizeof(mask);
    if (::sysctl(mib.data(), static_cast<unsigned>(mib.size()), &mask, &size, nullptr, 0) == 0)
        return static_cast<mode_t>(mask);
    return Error{errno, "Cannot read the process file creation mask"};
#else
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.starts_with("Umask:")) return static_cast<mode_t>(std::strtoul(line.c_str() + 6, nullptr, 8));
    }
    return mode_t{022};  // procfs недоступна — типичное значение Linux
#endif
}

int fsync_dir(const stdfs::path& dir) noexcept {
    const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);  // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX API
    if (fd < 0) return errno;
    const int err = ::fsync(fd) == 0 ? 0 : errno;
    close_fd(fd);
    // Некоторые ФС не поддерживают fsync каталога — это не ошибка сохранения.
    return err == EINVAL || err == ENOTSUP ? 0 : err;
}

std::string revision_of(const struct stat& st) {
    const auto modified = st.st_mtim;
    const auto changed = st.st_ctim;
    return std::format("posix1:{}:{}:{}:{}:{}:{}:{}", st.st_dev, st.st_ino, st.st_size,
                       modified.tv_sec, modified.tv_nsec, changed.tv_sec, changed.tv_nsec);
}

}  // namespace

Result<std::optional<std::string>> file_revision(const stdfs::path& path) {
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) {
        const int error = errno;
        if (error == ENOENT) return std::optional<std::string>{};
        return errno_error(error, "cannot stat", path);
    }
    if (!S_ISREG(st.st_mode)) return errno_error(EINVAL, "not a regular file", path);
    return std::optional<std::string>{revision_of(st)};
}

Result<std::optional<std::string>> verified_file_revision(const stdfs::path& path,
                                                          std::string_view expected,
                                                          const std::function<bool()>& cancelled) {
    if (!valid_content_digest(expected)) return Error{EINVAL, "Invalid file content digest"};
    // Не открываем FIFO как блокирующий поток и не читаем бесконечно растущий файл.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): POSIX API
    const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return errno_error(errno, "cannot open", path);
    // NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): локальный guard fd
    struct Close {
        int fd;
        ~Close() { close_fd(fd); }
    };
    const Close guard{fd};
    struct stat before{};
    if (::fstat(fd, &before) != 0) return errno_error(errno, "cannot stat", path);
    if (!S_ISREG(before.st_mode) || before.st_size < 0)
        return errno_error(EINVAL, "not a regular file", path);
    auto digest = ContentDigest::create();
    if (!digest) return digest.error();
    std::array<char, 65536> bytes{};
    off_t remaining = before.st_size;
    for (;;) {
        if (cancelled && cancelled()) return Error{ECANCELED, "File verification cancelled"};
        const auto count = ::read(fd, bytes.data(), bytes.size());
        if (count < 0) {
            if (errno == EINTR) continue;
            return errno_error(errno, "cannot read", path);
        }
        if (count == 0) break;
        if (count > remaining) return std::optional<std::string>{};
        remaining -= count;
        if (const auto status = digest->update({bytes.data(), static_cast<std::size_t>(count)});
            !status)
            return status.error();
    }
    struct stat after{};
    if (::fstat(fd, &after) != 0) return errno_error(errno, "cannot stat", path);
    if (remaining != 0 || revision_of(before) != revision_of(after))
        return std::optional<std::string>{};
    const auto actual = digest->finish();
    if (!actual) return actual.error();
    if (*actual != expected) return std::optional<std::string>{};
    const auto revision = file_revision(path);
    if (!revision) return revision.error();
    if (*revision != std::optional<std::string>{revision_of(after)})
        return std::optional<std::string>{};
    return *revision;
}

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

Result<std::string> read_file_bounded(const stdfs::path& path, std::size_t limit) {
    // NONBLOCK не даёт зависнуть на FIFO при подмене пути; проверяем именно открытый fd.
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);  // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX
    if (fd < 0) return errno_error(errno, "cannot open", path);
    struct stat info {};
    if (::fstat(fd, &info) != 0) {
        const int error = errno; close_fd(fd); return errno_error(error, "cannot stat", path);
    }
    if (!S_ISREG(info.st_mode)) {
        close_fd(fd); return Error{kErrorNotRegular, "Not a regular file"};
    }
    if (std::cmp_greater(info.st_size, limit)) {
        close_fd(fd); return Error{kErrorTooLarge, "File exceeds the read limit"};
    }
    std::string result;
    std::array<char, 65536> buffer{};
    for (;;) {
        const auto remaining = limit - result.size();
        const auto chunk = remaining < buffer.size() ? remaining + 1 : buffer.size();
        const auto count = ::read(fd, buffer.data(), chunk);
        if (count < 0) {
            if (errno == EINTR) continue;
            const int error = errno; close_fd(fd); return errno_error(error, "cannot read", path);
        }
        if (count == 0) break;
        if (std::cmp_greater(count, remaining)) {
            close_fd(fd); return Error{kErrorTooLarge, "File exceeds the read limit"};
        }
        result.append(buffer.data(), static_cast<std::size_t>(count));
    }
    close_fd(fd);
    return result;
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
    auto mode = static_cast<mode_t>(st.st_mode & 07777);
    if (!have_original) {
        const auto mask = current_umask();
        if (!mask) return mask.error();
        mode = static_cast<mode_t>(0666U & ~static_cast<unsigned>(*mask));
    }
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

Status AtomicFile::commit_checked(bool create_only, const std::function<Status()>& check, bool& published) {
    published = false;
    if (fd_ < 0) return Error{EBADF, "AtomicFile is not open"};
    if (::fsync(fd_) != 0) return errno_error(errno, "cannot flush", temp_);
    if (const int err = close_fd(std::exchange(fd_, -1)); err != 0)
        return errno_error(err, "cannot close", temp_);
    if (const auto ready = check(); !ready) return ready;
    if (create_only) {
        // link атомарно создаёт имя и никогда не подменяет существующую запись,
        // включая dangling symlink. Оба имени принадлежат одному обычному файлу.
        if (::link(temp_.c_str(), target_.c_str()) != 0) {
            if (errno == EEXIST) return Error{kErrorExists, "File already exists"};
            return errno_error(errno, "cannot create", target_);
        }
    } else {
        // EXCHANGE не создаст исчезнувшую цель. Старый inode остаётся под нашим
        // временным именем до уборки; hard links сохраняют прежнее содержимое.
#if defined(__linux__) || defined(RENAME_EXCHANGE)
        if (::renameat2(AT_FDCWD, temp_.c_str(), AT_FDCWD, target_.c_str(), RENAME_EXCHANGE) != 0) {
            if (errno == ENOENT) return Error{kErrorConflict, "File disappeared before replacement"};
            return errno_error(errno, "cannot replace", target_);
        }
#else
        // FreeBSD 14/15 без renameat2: повторная проверка существования перед
        // POSIX rename. Как и проверка содержимого выше, это не межпроцессный CAS.
        struct stat st {};
        if (::lstat(target_.c_str(), &st) != 0) {
            if (errno == ENOENT) return Error{kErrorConflict, "File disappeared before replacement"};
            return errno_error(errno, "cannot stat", target_);
        }
        if (!S_ISREG(st.st_mode)) return Error{kErrorConflict, "File type changed before replacement"};
        if (::rename(temp_.c_str(), target_.c_str()) != 0) return errno_error(errno, "cannot replace", target_);
        temp_.clear();
#endif
    }
    published = true;
    if (!temp_.empty() && ::unlink(temp_.c_str()) != 0) return errno_error(errno, "cannot remove temporary file", temp_);
    temp_.clear();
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

// ------------------------------------------------- переименование и корзина

namespace {

// Корзина freedesktop: Path= в .trashinfo — URL-кодированный путь (байты вне «безопасных» — %XX).
std::string percent_encode(std::string_view s) {
    static constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string out;
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' ||
                          c == '-' || c == '_' || c == '.' || c == '~';
        if (safe) {
            out.push_back(ch);
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4U]);
            out.push_back(kHex[c & 0xFU]);
        }
    }
    return out;
}

int rename_no_replace_errno(const stdfs::path& from, const stdfs::path& to) {
#if defined(__linux__) || defined(RENAME_NOREPLACE)
    if (::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) return 0;
    if (errno != EINVAL && errno != ENOSYS) return errno;  // ФС без RENAME_NOREPLACE — как ниже
#endif
    struct stat st{};
    if (::lstat(to.c_str(), &st) == 0) return EEXIST;
    return ::rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
}

// Каталог корзины с files/ и info/ (создаётся с правами 0700).
bool ensure_trash_dir(const stdfs::path& trash) {
    for (const stdfs::path& d : {trash, trash / "files", trash / "info"}) {
        if (::mkdir(d.c_str(), 0700) != 0 && errno != EEXIST) return false;
        struct stat st{};
        if (::lstat(d.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;  // ссылка вместо каталога — нет
    }
    return true;
}

// Переместить file в корзину trash; info_path — что записать в Path= (абсолютный путь или
// путь относительно раздела для $раздел/.Trash-$uid).
Status trash_into(const stdfs::path& trash, const stdfs::path& file, const stdfs::path& info_path) {
    const std::string name = to_utf8(file.filename());
    char date[32] = {};
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    if (::localtime_r(&now, &local)) (void)std::strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &local);
    const std::string info = std::format("[Trash Info]\nPath={}\nDeletionDate={}\n", percent_encode(info_path.string()), date);
    for (int n = 1; n < 10000; ++n) {
        const std::string candidate = n == 1 ? name : std::format("{}.{}", name, n);
        const stdfs::path info_file = trash / "info" / (candidate + ".trashinfo");
        // .trashinfo с O_EXCL — «бронь» имени (так требует спецификация).
        const int fd = ::open(info_file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);  // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX API
        if (fd < 0) {
            if (errno == EEXIST) continue;
            return errno_error(errno, "cannot move to trash", file);
        }
        const bool written = ::write(fd, info.data(), info.size()) == static_cast<ssize_t>(info.size());
        (void)close_fd(fd);
        if (!written) {
            ::unlink(info_file.c_str());
            return errno_error(EIO, "cannot move to trash", file);
        }
        const int err = rename_no_replace_errno(file, trash / "files" / candidate);
        if (err == 0) return {};
        ::unlink(info_file.c_str());
        if (err != EEXIST) return errno_error(err, "cannot move to trash", file);
    }
    return errno_error(EEXIST, "cannot move to trash", file);
}

}  // namespace

Status create_new_file(const stdfs::path& path) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);  // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX API; права — с учётом umask
    if (fd < 0) {
        if (errno == EEXIST) return Error{kErrorExists, std::format("'{}' already exists", to_utf8(path))};
        return errno_error(errno, "cannot create", path);
    }
    if (const int err = close_fd(fd); err != 0) return errno_error(err, "cannot create", path);
    return {};
}

Status rename_no_replace(const stdfs::path& from, const stdfs::path& to) {
    const int err = rename_no_replace_errno(from, to);
    if (err == 0) return {};
    if (err == EEXIST) return Error{kErrorExists, std::format("'{}' already exists", to_utf8(to))};
    return errno_error(err, "cannot move", from);
}

Status move_to_trash(const stdfs::path& path) {
    std::error_code ec;
    const stdfs::path file = stdfs::absolute(path, ec).lexically_normal();
    struct stat st{};
    if (::lstat(file.c_str(), &st) != 0) return errno_error(errno, "cannot move to trash", file);

    // Корзина пользователя — если файл на том же разделе (перенос — просто rename).
    stdfs::path data;
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {  // NOLINT(concurrency-mt-unsafe): только чтение
        data = xdg;
    } else if (const auto home = home_dir()) {
        data = *home / ".local" / "share";
    }
    if (!data.empty()) {
        stdfs::create_directories(data, ec);
        const stdfs::path trash = data / "Trash";
        struct stat ts{};
        if (ensure_trash_dir(trash) && ::stat(trash.c_str(), &ts) == 0 && ts.st_dev == st.st_dev)
            return trash_into(trash, file, file);
    }
    // Другой раздел: $раздел/.Trash-$uid (корень раздела — выше него другое устройство).
    stdfs::path top = file.parent_path();
    for (stdfs::path up = top.parent_path(); up != top; up = top.parent_path()) {
        struct stat us{};
        if (::stat(up.c_str(), &us) != 0 || us.st_dev != st.st_dev) break;
        top = up;
    }
    const stdfs::path trash = top / std::format(".Trash-{}", ::getuid());
    if (ensure_trash_dir(trash)) return trash_into(trash, file, file.lexically_relative(top));
    return Error{0, std::format("cannot move '{}' to trash: no trash on its drive", to_utf8(file))};
}

}  // namespace b3ed::fs
