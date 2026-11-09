// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "platform/fs.hpp"

#include <cstdlib>
#include <format>
#include <system_error>

#include "platform/fs_internal.hpp"

namespace b3ed::fs {

std::string to_utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

std::filesystem::path from_utf8(std::string_view utf8) {
    return {std::u8string(utf8.begin(), utf8.end())};
}

namespace detail {

Result<std::filesystem::path> resolve_write_target(const std::filesystem::path& target) {
    namespace stdfs = std::filesystem;
    const auto fail = [&](const std::error_code& ec) {
        return Error{ec.value(), std::format("cannot resolve '{}': {}", to_utf8(target), ec.message())};
    };

    std::error_code ec;
    stdfs::path p = stdfs::absolute(target, ec);
    if (ec) return fail(ec);
    constexpr int kMaxLinks = 40;  // как SYMLOOP_MAX в Linux
    for (int depth = 0; depth < kMaxLinks; ++depth) {
        const auto st = stdfs::symlink_status(p, ec);
        if (ec && ec != std::errc::no_such_file_or_directory) return fail(ec);
        if (!stdfs::is_symlink(st)) {
            stdfs::path resolved = stdfs::weakly_canonical(p, ec);
            if (ec) return fail(ec);
            return resolved;
        }
        const stdfs::path link = stdfs::read_symlink(p, ec);
        if (ec) return fail(ec);
        p = link.is_absolute() ? link : p.parent_path() / link;
    }
    return fail(std::make_error_code(std::errc::too_many_symbolic_link_levels));
}

}  // namespace detail

std::optional<std::filesystem::path> config_dir() {
    // NOLINTBEGIN(concurrency-mt-unsafe): окружение читается при запуске, до потоков
#ifdef _WIN32
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata) return std::filesystem::path(appdata) / "b3ed";
#else
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) return std::filesystem::path(xdg) / "b3ed";
    if (const char* home = std::getenv("HOME"); home && *home) return std::filesystem::path(home) / ".config" / "b3ed";
#endif
    // NOLINTEND(concurrency-mt-unsafe)
    return std::nullopt;
}

std::optional<std::filesystem::path> state_dir() {
    // NOLINTBEGIN(concurrency-mt-unsafe): окружение читается при запуске, до потоков
#ifdef _WIN32
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local) return std::filesystem::path(local) / "b3ed";
#else
    if (const char* xdg = std::getenv("XDG_STATE_HOME"); xdg && *xdg) return std::filesystem::path(xdg) / "b3ed";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::filesystem::path(home) / ".local" / "state" / "b3ed";
#endif
    // NOLINTEND(concurrency-mt-unsafe)
    return std::nullopt;
}

std::optional<std::filesystem::path> home_dir() {
    // NOLINTBEGIN(concurrency-mt-unsafe): окружение читается при запуске, до потоков
#ifdef _WIN32
    if (const char* profile = std::getenv("USERPROFILE"); profile && *profile) return std::filesystem::path(profile);
#else
    if (const char* home = std::getenv("HOME"); home && *home) return std::filesystem::path(home);
#endif
    // NOLINTEND(concurrency-mt-unsafe)
    return std::nullopt;
}

std::optional<std::filesystem::file_time_type> modification_time(const std::filesystem::path& path) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(path, ec);
    if (ec) return std::nullopt;
    return t;
}

Status write_file_atomic(const std::filesystem::path& path, std::string_view data) {
    auto file = AtomicFile::create(path);
    if (!file) return file.error();
    if (auto st = file->write(data); !st) return st;
    return file->commit();
}

}  // namespace b3ed::fs
