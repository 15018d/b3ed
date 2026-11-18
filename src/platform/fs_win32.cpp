// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <format>
#include <random>
#include <string>
#include <utility>

#include "platform/fs.hpp"
#include "platform/fs_internal.hpp"

namespace b3ed::fs {

Result<std::filesystem::path> executable_path() {
    std::wstring buffer(32768, L'\0');
    const auto size = ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (size == 0 || size == buffer.size()) return Error{0, "Cannot locate the editor executable"};
    buffer.resize(size);
    return std::filesystem::path(buffer);
}
namespace {

namespace stdfs = std::filesystem;

// Текст системной ошибки в UTF-8. std::system_category() в MinGW не знает
// кодов GetLastError(), поэтому используем FormatMessageW напрямую.
std::string win_message(DWORD err) {
    wchar_t* buf = nullptr;
    const DWORD len = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, err, 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    if (len == 0 || !buf) return std::format("error {}", err);

    std::wstring_view w(buf, len);
    while (!w.empty() && (w.back() == L'\r' || w.back() == L'\n' || w.back() == L' ')) w.remove_suffix(1);
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr,
                                        0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(std::max(n, 0)), '\0');
    if (n > 0)
        ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n,
                              nullptr, nullptr);
    ::LocalFree(buf);
    return out;
}

Error win_error(DWORD err, std::string_view what, const stdfs::path& path) {
    return Error{static_cast<int>(err), std::format("{} '{}': {}", what, to_utf8(path), win_message(err))};
}

HANDLE as_handle(void* h) noexcept { return static_cast<HANDLE>(h); }

}  // namespace

Result<std::optional<std::string>> file_revision(const stdfs::path& path) {
    const HANDLE handle = ::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto error = ::GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
            return std::optional<std::string>{};
        return win_error(error, "cannot stat", path);
    }
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    bool ok = ::GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)) &&
        ::GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard));
    auto error = ok ? ERROR_SUCCESS : ::GetLastError();
    std::string id;
    if (ok) {
        FILE_ID_INFO identity{};
        if (::GetFileInformationByHandleEx(handle, FileIdInfo, &identity, sizeof(identity))) {
            id = std::format("128:{}:", identity.VolumeSerialNumber);
            for (const auto byte : identity.FileId.Identifier) id += std::format("{:02x}", byte);
        } else {
            error = ::GetLastError();
            // Старые системы и некоторые ФС не поддерживают 128-битный FileIdInfo.
            BY_HANDLE_FILE_INFORMATION legacy{};
            ok = (error == ERROR_INVALID_PARAMETER || error == ERROR_INVALID_FUNCTION || error == ERROR_NOT_SUPPORTED) &&
                ::GetFileInformationByHandle(handle, &legacy);
            if (ok) id = std::format("64:{}:{}:{}", legacy.dwVolumeSerialNumber, legacy.nFileIndexHigh, legacy.nFileIndexLow);
            else error = ::GetLastError();
        }
    }
    ::CloseHandle(handle);
    if (!ok) return win_error(error, "cannot stat", path);
    if (standard.Directory) return win_error(ERROR_DIRECTORY_NOT_SUPPORTED, "not a regular file", path);
    return std::optional<std::string>{std::format("win1:{}:{}:{}:{}", id,
        standard.EndOfFile.QuadPart, basic.LastWriteTime.QuadPart, basic.ChangeTime.QuadPart)};
}

Result<std::string> read_file(const stdfs::path& path) {
    const DWORD attrs = ::GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) return win_error(::GetLastError(), "cannot open", path);
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) return win_error(ERROR_DIRECTORY_NOT_SUPPORTED, "cannot open", path);

    // FILE_SHARE_* — не мешаем другим программам, которые держат файл открытым.
    const HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
                                   nullptr);
    if (h == INVALID_HANDLE_VALUE) return win_error(::GetLastError(), "cannot open", path);

    LARGE_INTEGER size{};
    if (!::GetFileSizeEx(h, &size)) {
        const DWORD err = ::GetLastError();
        ::CloseHandle(h);
        return win_error(err, "cannot stat", path);
    }

    std::string data;
    data.resize(size.QuadPart > 0 ? static_cast<std::size_t>(size.QuadPart) : 4096);
    std::size_t len = 0;
    for (;;) {
        if (len == data.size()) data.resize(data.size() * 2);
        // ReadFile принимает DWORD — читаем порциями не больше 1 ГБ.
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(data.size() - len, 1u << 30));
        DWORD got = 0;
        if (!::ReadFile(h, data.data() + len, chunk, &got, nullptr)) {
            const DWORD err = ::GetLastError();
            ::CloseHandle(h);
            return win_error(err, "cannot read", path);
        }
        if (got == 0) break;
        len += got;
    }
    ::CloseHandle(h);
    data.resize(len);
    return data;
}

Result<std::string> read_file_bounded(const stdfs::path& path, std::size_t limit) {
    const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return win_error(::GetLastError(), "cannot open", path);
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileType(file) != FILE_TYPE_DISK) {
        ::CloseHandle(file); return Error{kErrorNotRegular, "Not a regular file"};
    }
    if (!::GetFileInformationByHandle(file, &info)) {
        const auto error = ::GetLastError(); ::CloseHandle(file); return win_error(error, "cannot stat", path);
    }
    if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        ::CloseHandle(file); return Error{kErrorNotRegular, "Not a regular file"};
    }
    const auto size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32U) | info.nFileSizeLow;
    if (size > limit) { ::CloseHandle(file); return Error{kErrorTooLarge, "File exceeds the read limit"}; }
    std::string result;
    std::array<char, 65536> buffer{};
    for (;;) {
        const auto remaining = limit - result.size();
        const auto chunk = remaining < buffer.size() ? remaining + 1 : buffer.size();
        DWORD count = 0;
        if (!::ReadFile(file, buffer.data(), static_cast<DWORD>(chunk), &count, nullptr)) {
            const auto error = ::GetLastError(); ::CloseHandle(file); return win_error(error, "cannot read", path);
        }
        if (count == 0) break;
        if (count > remaining) { ::CloseHandle(file); return Error{kErrorTooLarge, "File exceeds the read limit"}; }
        result.append(buffer.data(), count);
    }
    ::CloseHandle(file);
    return result;
}

// ------------------------------------------------------------------ AtomicFile

Result<AtomicFile> AtomicFile::create(const stdfs::path& target) {
    AtomicFile f;
    auto resolved = detail::resolve_write_target(target);
    if (!resolved) return resolved.error();
    f.target_ = std::move(*resolved);

    const DWORD attrs = ::GetFileAttributesW(f.target_.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        if (attrs & FILE_ATTRIBUTE_DIRECTORY) return win_error(ERROR_DIRECTORY_NOT_SUPPORTED, "cannot write", f.target_);
        if (attrs & FILE_ATTRIBUTE_READONLY) return win_error(ERROR_ACCESS_DENIED, "cannot write read-only file", f.target_);
    }

    // Уникальное имя рядом с целевым файлом: ReplaceFileW/MoveFileExW атомарны
    // только в пределах одного тома.
    thread_local std::mt19937_64 rng{std::random_device{}()};
    const stdfs::path dir = f.target_.parent_path();
    for (int attempt = 0; attempt < 100; ++attempt) {
        const stdfs::path temp =
            dir / std::format(L".{}.b3ed-{:016x}.tmp", f.target_.filename().wstring(), rng());
        const HANDLE h = ::CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            f.handle_ = h;
            f.temp_ = temp;
            return f;
        }
        const DWORD err = ::GetLastError();
        if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS)
            return win_error(err, "cannot create temporary file in", dir);
    }
    return win_error(ERROR_FILE_EXISTS, "cannot create temporary file in", dir);
}

AtomicFile::AtomicFile(AtomicFile&& other) noexcept
    : target_(std::move(other.target_)),
      temp_(std::move(other.temp_)),
      handle_(std::exchange(other.handle_, nullptr)) {
    other.temp_.clear();
}

AtomicFile& AtomicFile::operator=(AtomicFile&& other) noexcept {
    if (this != &other) {
        abort();
        target_ = std::move(other.target_);
        temp_ = std::move(other.temp_);
        handle_ = std::exchange(other.handle_, nullptr);
        other.temp_.clear();
    }
    return *this;
}

AtomicFile::~AtomicFile() { abort(); }

void AtomicFile::abort() noexcept {
    if (handle_) ::CloseHandle(as_handle(std::exchange(handle_, nullptr)));
    if (!temp_.empty()) {
        ::DeleteFileW(temp_.c_str());
        temp_.clear();
    }
}

Status AtomicFile::write(std::string_view data) {
    if (!handle_) return Error{ERROR_INVALID_HANDLE, "AtomicFile is not open"};
    while (!data.empty()) {
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(data.size(), 1u << 30));
        DWORD written = 0;
        if (!::WriteFile(as_handle(handle_), data.data(), chunk, &written, nullptr))
            return win_error(::GetLastError(), "cannot write", temp_);
        data.remove_prefix(written);
    }
    return {};
}

Status AtomicFile::commit() {
    if (!handle_) return Error{ERROR_INVALID_HANDLE, "AtomicFile is not open"};

    if (!::FlushFileBuffers(as_handle(handle_))) return win_error(::GetLastError(), "cannot flush", temp_);
    if (!::CloseHandle(as_handle(std::exchange(handle_, nullptr))))
        return win_error(::GetLastError(), "cannot close", temp_);

    if (::GetFileAttributesW(target_.c_str()) != INVALID_FILE_ATTRIBUTES) {
        // ReplaceFileW сохраняет атрибуты, ACL, время создания и потоки оригинала.
        if (!::ReplaceFileW(target_.c_str(), temp_.c_str(), nullptr,
                            REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr,
                            nullptr))
            return win_error(::GetLastError(), "cannot replace", target_);
    } else if (!::MoveFileExW(temp_.c_str(), target_.c_str(), MOVEFILE_WRITE_THROUGH)) {
        return win_error(::GetLastError(), "cannot create", target_);
    }
    temp_.clear();
    return {};
}

Status AtomicFile::commit_checked(bool create_only, const std::function<Status()>& check, bool& published) {
    published = false;
    if (!handle_) return Error{ERROR_INVALID_HANDLE, "AtomicFile is not open"};
    if (!::FlushFileBuffers(as_handle(handle_))) return win_error(::GetLastError(), "cannot flush", temp_);
    if (!::CloseHandle(as_handle(std::exchange(handle_, nullptr))))
        return win_error(::GetLastError(), "cannot close", temp_);
    if (const auto ready = check(); !ready) return ready;
    if (create_only) {
        if (!::MoveFileExW(temp_.c_str(), target_.c_str(), MOVEFILE_WRITE_THROUGH)) {
            const auto error = ::GetLastError();
            if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)
                return Error{kErrorExists, "File already exists"};
            return win_error(error, "cannot create", target_);
        }
    } else {
        // ReplaceFileW может переместить оригинал и затем вернуть ошибку. Сохраняем
        // backup: даже при ERROR_UNABLE_TO_MOVE_REPLACEMENT_2 прежний текст не исчезнет.
        // Имя резервируем эксклюзивно, чтобы не перезаписать чужой backup.
        auto backup = temp_; backup += L".original";
        const HANDLE reserved = ::CreateFileW(backup.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (reserved == INVALID_HANDLE_VALUE) return win_error(::GetLastError(), "cannot reserve backup", backup);
        ::CloseHandle(reserved);
        if (const auto ready = check(); !ready) { ::DeleteFileW(backup.c_str()); return ready; }
        if (!::ReplaceFileW(target_.c_str(), temp_.c_str(), backup.c_str(),
            REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr, nullptr)) {
            const auto error = ::GetLastError();
            if (error == ERROR_UNABLE_TO_MOVE_REPLACEMENT || error == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2)
                return Error{kErrorPublicationUnknown, std::format("Replacement state is unknown ({}); inspect '{}' and backup '{}'",
                    error, to_utf8(target_), to_utf8(backup))};
            ::DeleteFileW(backup.c_str());
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                return Error{kErrorConflict, "File disappeared before replacement"};
            return win_error(error, "cannot replace", target_);
        }
        published = true;
        temp_.clear();
        if (!::DeleteFileW(backup.c_str())) return win_error(::GetLastError(), "cannot remove backup", backup);
        return {};
    }
    published = true;
    temp_.clear();
    return {};
}

// ---------------------------------------------------------------- FileLock

Result<FileLock> FileLock::try_lock(const stdfs::path& path) {
    // Без FILE_SHARE_*: второй процесс получит ERROR_SHARING_VIOLATION, пока мы держим файл.
    const HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = ::GetLastError();
        if (err == ERROR_SHARING_VIOLATION)
            return Error{kLockBusy, std::format("'{}' is locked by another process", to_utf8(path))};
        return win_error(err, "cannot lock", path);
    }
    FileLock lock;
    lock.handle_ = h;
    return lock;
}

FileLock::FileLock(FileLock&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

FileLock& FileLock::operator=(FileLock&& other) noexcept {
    if (this != &other) {
        release();
        handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
}

FileLock::~FileLock() { release(); }

void FileLock::release() noexcept {
    if (handle_) ::CloseHandle(as_handle(std::exchange(handle_, nullptr)));
}

// ------------------------------------------------- переименование и корзина

Status create_new_file(const stdfs::path& path) {
    const HANDLE h = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = ::GetLastError();
        if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS)
            return Error{kErrorExists, std::format("'{}' already exists", to_utf8(path))};
        return win_error(err, "cannot create", path);
    }
    ::CloseHandle(h);
    return {};
}

Status rename_no_replace(const stdfs::path& from, const stdfs::path& to) {
    // Без MOVEFILE_REPLACE_EXISTING цель не перезаписывается; COPY_ALLOWED — файл на другой диск.
    if (::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_COPY_ALLOWED)) return {};
    const DWORD err = ::GetLastError();
    if (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)
        return Error{kErrorExists, std::format("'{}' already exists", to_utf8(to))};
    return win_error(err, "cannot move", from);
}

Status move_to_trash(const stdfs::path& path) {
    std::error_code ec;
    std::wstring from = stdfs::absolute(path, ec).lexically_normal().wstring();
    from.push_back(L'\0');  // список путей завершается двумя нулями
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    // ALLOWUNDO — в корзину; WANTNUKEWARNING — если в корзину нельзя, спросить, а не удалить молча.
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING;
    const int rc = ::SHFileOperationW(&op);
    if (rc != 0 || op.fAnyOperationsAborted)
        return Error{rc, std::format("cannot move '{}' to the Recycle Bin (error {})", to_utf8(path), rc)};
    return {};
}

}  // namespace b3ed::fs
