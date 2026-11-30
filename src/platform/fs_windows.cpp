// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Файлы Windows: UTF-16, проверенные HANDLE и атомарная замена с сохранением ACL.
#include "platform/windows.hpp"

// Заголовки SDK ниже требуют уже объявленных Win32-типов.
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <format>
#include <limits>

#include "platform/content_digest.hpp"

#include "platform/fs.hpp"
#include "platform/fs_internal.hpp"

namespace b3ed::fs {
namespace {
using platform::win::error;
using platform::win::Handle;
HANDLE native(std::intptr_t value) {
    // NOLINTNEXTLINE(performance-no-int-to-ptr): HANDLE хранится в intptr_t
    return reinterpret_cast<HANDLE>(value);
}
constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
Result<std::string> revision_of(HANDLE handle) {
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO basic{};
    if (GetFileType(handle) != FILE_TYPE_DISK) return Error{kErrorNotRegular, "Not a regular file"};
    if (!GetFileInformationByHandle(handle, &info) ||
        !GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)))
        return error("Cannot inspect file");
    if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return Error{kErrorNotRegular, "Not a regular file"};
    return std::format("win1:{}:{}:{}:{}:{}:{}:{}", info.dwVolumeSerialNumber, info.nFileIndexHigh,
                       info.nFileIndexLow, info.nFileSizeHigh, info.nFileSizeLow,
                       basic.LastWriteTime.QuadPart, basic.ChangeTime.QuadPart);
}
bool missing(DWORD code) {
    return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND;
}
Result<Handle> open_read(const std::filesystem::path& path) {
    if (const auto status = check_path_support(path); !status) return status.error();
    // Устройства и pipe namespace не должны превращать чтение файла в IPC.
    const auto& text = path.native();
    if (text.starts_with(L"\\\\.\\") || text.starts_with(L"\\\\?\\pipe\\"))
        return Error{kErrorNotRegular, "Device paths are not supported"};
    Handle handle(CreateFileW(path.c_str(), GENERIC_READ, kShare, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!handle) return error("Cannot open file '" + to_utf8(path) + "'");
    if (const auto revision = revision_of(handle.get()); !revision) return revision.error();
    return handle;
}
Result<FileSnapshot> read_regular(const std::filesystem::path& path,
                                  std::optional<std::size_t> limit,
                                  const std::function<bool()>& cancelled) {
    const auto stopped = [&] { return cancelled && cancelled(); };
    if (stopped()) return Error{ECANCELED, "File read cancelled"};
    auto handle = open_read(path);
    if (!handle) return handle.error();
    auto before = revision_of(handle->get());
    if (!before) return before.error();
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle->get(), &size)) return error("Cannot inspect file size");
    FileSnapshot result;
    const auto capacity = result.bytes.max_size();
    if (size.QuadPart < 0 ||
        std::cmp_greater(size.QuadPart, std::min(limit.value_or(capacity), capacity)))
        return Error{kErrorTooLarge, "File exceeds the read limit"};
    const auto maximum = limit.value_or(static_cast<std::size_t>(size.QuadPart));
    auto digest = ContentDigest::create();
    if (!digest) return digest.error();
    std::array<char, 65536> buffer{};
    for (;;) {
        if (stopped()) return Error{ECANCELED, "File read cancelled"};
        DWORD count = 0;
        const auto remaining = maximum - result.bytes.size();
        const auto chunk = remaining < buffer.size() ? remaining + 1 : buffer.size();
        if (!ReadFile(handle->get(), buffer.data(), static_cast<DWORD>(chunk), &count, nullptr))
            return error("Cannot read file");
        if (!count) break;
        if (count > remaining)
            return Error{limit ? kErrorTooLarge : kErrorConflict, "File grew during reading"};
        const std::string_view bytes(buffer.data(), count);
        if (!limit) {
            if (const auto status = digest->update(bytes); !status) return status.error();
        }
        result.bytes.append(bytes);
    }
    if (stopped()) return Error{ECANCELED, "File read cancelled"};
    if (!limit) {
        const auto after = revision_of(handle->get());
        const auto current = file_revision(path);
        if (!after) return after.error();
        if (!current) return current.error();
        if (*before != *after || *current != std::optional<std::string>{*after} ||
            result.bytes.size() != static_cast<std::size_t>(size.QuadPart))
            return Error{kErrorConflict, "File changed during reading"};
        auto hash = digest->finish();
        if (!hash) return hash.error();
        result.revision = *after;
        result.digest = std::move(*hash);
    }
    return result;
}
Status inspect_target(const std::filesystem::path& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        const DWORD code = GetLastError();
        if (missing(code)) return {};
        return error("Cannot inspect write target", code);
    }
    if (attrs & (static_cast<DWORD>(FILE_ATTRIBUTE_DIRECTORY) | FILE_ATTRIBUTE_REPARSE_POINT))
        return Error{kErrorNotRegular, "Write target is not a regular file"};
    if (attrs & FILE_ATTRIBUTE_READONLY)
        return Error{ERROR_ACCESS_DENIED, "Write target is read-only"};
    const Handle writable(CreateFileW(path.c_str(), GENERIC_WRITE, kShare, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!writable) return error("Write target is not writable");
    return {};
}
}  // namespace
Result<std::filesystem::path> canonical_path(const std::filesystem::path& path) {
    if (const auto status = check_path_support(path); !status) return status.error();
    const Handle handle(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, kShare, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!handle) return error("Cannot open path for canonicalization");
    std::wstring buffer(32768, L'\0');
    const auto size = GetFinalPathNameByHandleW(handle.get(), buffer.data(),
        static_cast<DWORD>(buffer.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!size) return error("Cannot resolve canonical path");
    if (size >= buffer.size()) return Error{ERROR_FILENAME_EXCED_RANGE, "Canonical path is too long"};
    buffer.resize(size);
    // DOS-имя API имеет префикс \\?\; остальной код использует пути с буквой диска.
    if (buffer.starts_with(L"\\\\?\\") && buffer.size() >= 6 && buffer[5] == L':') buffer.erase(0, 4);
    std::filesystem::path result(buffer);
    if (const auto status = check_path_support(result); !status) return status.error();
    return result;
}
Result<std::filesystem::path> executable_path() {
    std::wstring path(32768, L'\0');
    const auto size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!size || size >= path.size()) return error("Cannot locate editor executable");
    path.resize(size);
    return std::filesystem::path(path);
}
Result<std::string> read_file(const std::filesystem::path& path) {
    return read_file_bounded(path, std::string{}.max_size());
}
Result<std::string> read_file_bounded(const std::filesystem::path& path, std::size_t limit,
                                      const std::function<bool()>& cancelled) {
    auto result = read_regular(path, limit, cancelled);
    if (!result) return result.error();
    return std::move(result->bytes);
}
Result<FileSnapshot> read_file_snapshot(const std::filesystem::path& path,
                                        const std::function<bool()>& cancelled) {
    return read_regular(path, {}, cancelled);
}
Result<std::optional<std::string>> file_revision(const std::filesystem::path& path) {
    if (const auto status = check_path_support(path); !status) return status.error();
    const Handle handle(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, kShare, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!handle) {
        const DWORD code = GetLastError();
        if (missing(code)) return std::optional<std::string>{};
        return error("Cannot inspect file", code);
    }
    auto revision = revision_of(handle.get());
    if (!revision) return revision.error();
    return std::optional<std::string>{std::move(*revision)};
}
Result<std::optional<std::string>> verified_file_revision(const std::filesystem::path& path,
                                                          std::string_view expected,
                                                          const std::function<bool()>& cancelled) {
    if (!valid_content_digest(expected)) return Error{EINVAL, "Invalid file content digest"};
    if (cancelled && cancelled()) return Error{ECANCELED, "File verification cancelled"};
    auto handle = open_read(path);
    if (!handle) return handle.error();
    const auto before = revision_of(handle->get());
    if (!before) return before.error();
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle->get(), &size)) return error("Cannot inspect file size");
    auto digest = ContentDigest::create();
    if (!digest) return digest.error();
    auto remaining = size.QuadPart;
    std::array<char, 65536> buffer{};
    for (;;) {
        if (cancelled && cancelled()) return Error{ECANCELED, "File verification cancelled"};
        DWORD count = 0;
        if (!ReadFile(handle->get(), buffer.data(), static_cast<DWORD>(buffer.size()), &count,
                      nullptr))
            return error("Cannot read file");
        if (!count) break;
        if (std::cmp_greater(count, remaining)) return std::optional<std::string>{};
        remaining -= count;
        if (const auto status = digest->update({buffer.data(), count}); !status)
            return status.error();
    }
    const auto after = revision_of(handle->get());
    if (!after) return after.error();
    auto hash = digest->finish();
    if (!hash) return hash.error();
    const auto current = file_revision(path);
    if (!current) return current.error();
    if (remaining || *hash != expected || *before != *after ||
        *current != std::optional<std::string>{*after})
        return std::optional<std::string>{};
    return *current;
}
Result<AtomicFile> AtomicFile::create(const std::filesystem::path& target) {
    auto resolved = detail::resolve_write_target(target);
    if (!resolved) return resolved.error();
    if (const auto status = inspect_target(*resolved); !status) return status.error();
    AtomicFile result;
    result.target_ = std::move(*resolved);
    static std::atomic<unsigned long long> counter{0};
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        result.temp_ =
            result.target_.parent_path() / (L".b3ed-" + std::to_wstring(GetCurrentProcessId()) +
                                            L"-" + std::to_wstring(++counter));
        // NOLINTNEXTLINE(misc-const-correctness): HANDLE — непрозрачный указатель SDK
        auto* const handle = CreateFileW(result.temp_.c_str(), GENERIC_WRITE, 0, nullptr,
                                          CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            result.fd_ = reinterpret_cast<std::intptr_t>(handle);
            return result;
        }
        const auto code = GetLastError();
        result.temp_.clear();
        if (code != ERROR_FILE_EXISTS) return error("Cannot create temporary file", code);
    }
    return Error{ERROR_FILE_EXISTS, "Cannot allocate temporary filename"};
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
AtomicFile::~AtomicFile() {
    abort();
}
void AtomicFile::abort() noexcept {
    if (fd_ != -1) CloseHandle(native(std::exchange(fd_, -1)));
    if (!temp_.empty()) {
        DeleteFileW(temp_.c_str());
        temp_.clear();
    }
}
// NOLINTNEXTLINE(readability-make-member-function-const): единый API с POSIX-реализацией
Status AtomicFile::write(std::string_view data) {
    if (fd_ == -1) return Error{ERROR_INVALID_HANDLE, "Atomic file is closed"};
    return platform::win::write_pipe(native(fd_), data);
}
Status AtomicFile::commit() {
    bool published = false;
    // При обычном сохранении разрешено создание отсутствующей цели.
    const auto exists = GetFileAttributesW(target_.c_str()) != INVALID_FILE_ATTRIBUTES;
    return commit_checked(!exists, [&] { return inspect_target(target_); }, published);
}
Status AtomicFile::commit_checked(bool create_only, const std::function<Status()>& check,
                                  bool& published) {
    return commit_checked(create_only, check, published, {});
}

Status AtomicFile::commit_checked(bool create_only, const std::function<Status()>& check,
                                  bool& published, const std::function<void()>& on_published) {
    published = false;
    if (fd_ == -1) return Error{ERROR_INVALID_HANDLE, "Atomic file is closed"};
    if (!FlushFileBuffers(native(fd_))) return error("Cannot flush temporary file");
    if (!CloseHandle(native(std::exchange(fd_, -1)))) return error("Cannot close temporary file");
    if (const auto status = check(); !status) return status;
    if (const auto status = inspect_target(target_); !status) return status;
    const BOOL success =
        create_only ? MoveFileExW(temp_.c_str(), target_.c_str(), MOVEFILE_WRITE_THROUGH)
                    : ReplaceFileW(target_.c_str(), temp_.c_str(), nullptr, 0, nullptr, nullptr);
    if (!success) {
        const auto code = GetLastError();
        if (create_only && (code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS))
            return Error{kErrorExists, "File already exists"};
        if (!create_only && missing(code))
            return Error{kErrorConflict, "File disappeared before replacement"};
        if (code == ERROR_UNABLE_TO_MOVE_REPLACEMENT || code == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2)
            return Error{kErrorPublicationUnknown, "File replacement state requires verification"};
        return error("Cannot publish file", code);
    }
    temp_.clear();
    published = true;
    if (on_published) on_published();
    return {};
}
Result<FileLock> FileLock::try_lock(const std::filesystem::path& path) {
    Handle handle(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!handle) return error("Cannot open lock file");
    OVERLAPPED overlap{};
    if (!LockFileEx(handle.get(), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD,
                    MAXDWORD, &overlap)) {
        if (GetLastError() == ERROR_LOCK_VIOLATION)
            return Error{kLockBusy, "Session is locked by another process"};
        return error("Cannot lock file");
    }
    FileLock result;
    result.fd_ = reinterpret_cast<std::intptr_t>(handle.release());
    return result;
}
FileLock::FileLock(FileLock&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
FileLock& FileLock::operator=(FileLock&& other) noexcept {
    if (this != &other) {
        release();
        fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
}
FileLock::~FileLock() {
    release();
}
void FileLock::release() noexcept {
    if (fd_ != -1) CloseHandle(native(std::exchange(fd_, -1)));
}
Status create_new_file(const std::filesystem::path& path) {
    const Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
    if (file) return {};
    const auto code = GetLastError();
    if (code == ERROR_FILE_EXISTS || code == ERROR_ALREADY_EXISTS)
        return Error{kErrorExists, "File already exists"};
    return error("Cannot create file", code);
}
Status rename_no_replace(const std::filesystem::path& from, const std::filesystem::path& to) {
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) return {};
    const auto code = GetLastError();
    if (code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS)
        return Error{kErrorExists, "File already exists"};
    return error("Cannot rename file", code);
}
Status move_to_trash(const std::filesystem::path& path) {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized))
        return error("Cannot initialize recycle bin", static_cast<DWORD>(initialized));
    // NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): локальная защита, не копируется
    struct ComScope {
        ~ComScope() { CoUninitialize(); }
    } const scope;
    IFileOperation* operation = nullptr;
    HRESULT status = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&operation));
    if (FAILED(status)) return error("Cannot open recycle bin", static_cast<DWORD>(status));
    // NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): локальная защита, не копируется
    struct Release {
        IFileOperation* p;
        ~Release() { p->Release(); }
    } const release{operation};
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(path, ec);
    if (ec) return Error{ec.value(), ec.message()};
    IShellItem* item = nullptr;
    status = SHCreateItemFromParsingName(absolute.c_str(), nullptr, IID_PPV_ARGS(&item));
    if (FAILED(status)) return error("Cannot locate recycle item", static_cast<DWORD>(status));
    // NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): локальная защита, не копируется
    struct ItemRelease {
        IShellItem* p;
        ~ItemRelease() { p->Release(); }
    } const item_release{item};
    // FOFX_RECYCLEONDELETE запрещает тихое окончательное удаление вместо корзины.
    status = operation->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI |
                                          FOF_SILENT | FOFX_RECYCLEONDELETE);
    if (SUCCEEDED(status)) status = operation->DeleteItem(item, nullptr);
    if (SUCCEEDED(status)) status = operation->PerformOperations();
    BOOL aborted = TRUE;
    if (SUCCEEDED(status)) status = operation->GetAnyOperationsAborted(&aborted);
    if (FAILED(status) || aborted)
        return error("Cannot recycle file", static_cast<DWORD>(FAILED(status) ? status : E_ABORT));
    return {};
}
}  // namespace b3ed::fs
