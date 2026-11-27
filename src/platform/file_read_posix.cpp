// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Чтение обычных файлов Linux/FreeBSD: проверенный fd, квота, отмена и снимок диска.

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <format>
#include <system_error>
#include <utility>

#include "platform/content_digest.hpp"
#include "platform/fs.hpp"
#include "platform/fs_internal.hpp"

namespace b3ed::fs {
namespace {

Error read_error(int code, std::string_view message, const std::filesystem::path& path) {
    return {
        code,
        std::format("{} '{}': {}", message, to_utf8(path), std::system_category().message(code)),
    };
}

// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): локальный guard fd
struct ReadHandle {
    int fd;
    ~ReadHandle() { ::close(fd); }  // Не повторяем close при EINTR: fd уже может быть свободен.
};

Result<FileSnapshot> read_regular(const std::filesystem::path& path,
                                  std::optional<std::size_t> limit,
                                  const std::function<bool()>& cancelled) {
    const auto cancel = [&] { return cancelled && cancelled(); };
    const auto cancelled_error = [&] { return read_error(ECANCELED, "file read cancelled", path); };
    if (cancel()) return cancelled_error();
    // NONBLOCK защищает и от подмены пути на FIFO между stat и open. NOCTTY
    // не позволяет случайно сделать открытый терминал управляющим для процесса.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): POSIX API
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) return read_error(errno, "cannot open", path);
    const ReadHandle handle{fd};
    struct stat before{};
    if (::fstat(fd, &before) != 0) return read_error(errno, "cannot stat", path);
    if (!S_ISREG(before.st_mode))
        return Error{kErrorNotRegular, std::format("Not a regular file: '{}'", to_utf8(path))};
    const bool snapshot = !limit;
    FileSnapshot result;
    const auto capacity = result.bytes.max_size();
    if (before.st_size < 0 ||
        std::cmp_greater(before.st_size, std::min(limit.value_or(capacity), capacity)))
        return Error{
            kErrorTooLarge,
            std::format("File exceeds the read limit: '{}'", to_utf8(path)),
        };
    const auto maximum =
        std::min(limit.value_or(static_cast<std::size_t>(before.st_size)), capacity);
    std::optional<ContentDigest> digest;
    std::string revision;
    if (snapshot) {
        revision = detail::file_revision_of(before);
        auto hash = ContentDigest::create();
        if (!hash) return hash.error();
        digest = std::move(*hash);
    }
    std::array<char, 65536> buffer{};
    // Не выделяем память под весь st_size: большой sparse-файл можно отменить,
    // не резервируя гигабайты до первого чтения.
    result.bytes.reserve(
        std::min({static_cast<std::size_t>(before.st_size), maximum, buffer.size()}));
    for (;;) {
        if (cancel()) return cancelled_error();
        const auto remaining = maximum - result.bytes.size();
        const auto chunk = remaining < buffer.size() ? remaining + 1 : buffer.size();
        const auto count = ::read(fd, buffer.data(), chunk);
        if (count < 0) {
            if (errno == EINTR) continue;
            return read_error(errno, "cannot read", path);
        }
        if (count == 0) break;
        if (std::cmp_greater(count, remaining)) {
            if (snapshot)
                return Error{
                    kErrorConflict,
                    std::format("File changed while reading: '{}'", to_utf8(path)),
                };
            return Error{
                kErrorTooLarge,
                std::format("File exceeds the read limit: '{}'", to_utf8(path)),
            };
        }
        const std::string_view bytes(buffer.data(), static_cast<std::size_t>(count));
        if (digest) {
            if (const auto status = digest->update(bytes); !status) return status.error();
        }
        result.bytes.append(bytes);
    }
    if (cancel()) return cancelled_error();
    if (snapshot) {
        struct stat after{};
        if (::fstat(fd, &after) != 0) return read_error(errno, "cannot stat", path);
        const auto current = file_revision(path);
        if (!current) return current.error();
        if (revision != *current || revision != detail::file_revision_of(after) ||
            std::cmp_not_equal(result.bytes.size(), before.st_size))
            return Error{
                kErrorConflict,
                std::format("File changed while reading: '{}'", to_utf8(path)),
            };
        if (!digest) return Error{EINVAL, "Missing file content digest"};
        auto hash = digest->finish();
        if (!hash) return hash.error();
        result.revision = std::move(revision);
        result.digest = std::move(*hash);
    }
    return result;
}

}  // namespace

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
    return read_regular(path, std::nullopt, cancelled);
}

}  // namespace b3ed::fs
