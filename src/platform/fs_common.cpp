// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "platform/fs.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <format>
#include <system_error>

#include "platform/fs_internal.hpp"
#ifdef _WIN32
#include "platform/windows.hpp"
#endif

namespace b3ed::fs {

std::string to_utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

std::string to_generic_utf8(const std::filesystem::path& p) {
#ifdef _WIN32
    // generic_u8string в libstdc++ теряет начальные двойные разделители UNC.
    auto s = to_utf8(p);
    std::ranges::replace(s, '\\', '/');
    return s;
#else
    const auto s = p.generic_u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
#endif
}

std::filesystem::path from_utf8(std::string_view utf8) {
    return {std::u8string(utf8.begin(), utf8.end())};
}

bool AtomicFile::is_temporary_name(std::string_view name) noexcept {
    if (!name.starts_with('.')) return false;
    constexpr std::string_view marker = ".b3ed-";
    const auto at = name.rfind(marker);
    if (at == std::string_view::npos) return false;
    const auto suffix = name.substr(at + marker.size());
    const auto digit = [](char ch) { return ch >= '0' && ch <= '9'; };
    if (at == 0) {
        // Windows — .b3ed-<pid>-<counter>.
        const auto separator = suffix.find('-');
        return separator != std::string_view::npos && separator > 0 &&
               separator + 1 < suffix.size() && std::ranges::all_of(suffix.substr(0, separator), digit) &&
               std::ranges::all_of(suffix.substr(separator + 1), digit);
    }
    // POSIX — .<имя>.b3ed-<суффикс mkostemp>.
    return at > 1 && suffix.size() == 6 && std::ranges::all_of(suffix, [&](char ch) {
        return digit(ch) || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
    });
}

Status check_path_support(const std::filesystem::path& path) {
#ifdef _WIN32
    const auto text = to_generic_utf8(path);
    // libstdc++ не распознаёт UNC root-name: normal/absolute теряют сервер.
    if (text.starts_with("//"))
        return Error{EINVAL, "UNC and device paths are not supported; use a mapped drive letter"};
#else
    (void)path;
#endif
    return {};
}

namespace detail {

Result<std::filesystem::path> resolve_write_target(const std::filesystem::path& target) {
    if (const auto status = check_path_support(target); !status) return status.error();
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
#ifdef _WIN32
    if (auto p = platform::win::environment_path(L"APPDATA")) return *p / "b3ed";
    return std::nullopt;
#else
    // NOLINTBEGIN(concurrency-mt-unsafe): окружение читается при запуске, до потоков
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) return std::filesystem::path(xdg) / "b3ed";
    if (const char* home = std::getenv("HOME"); home && *home) return std::filesystem::path(home) / ".config" / "b3ed";
    // NOLINTEND(concurrency-mt-unsafe)
    return std::nullopt;
#endif
}

std::optional<std::filesystem::path> state_dir() {
#ifdef _WIN32
    if (auto p = platform::win::environment_path(L"LOCALAPPDATA")) return *p / "b3ed";
    return std::nullopt;
#else
    // NOLINTBEGIN(concurrency-mt-unsafe): окружение читается при запуске, до потоков
    if (const char* xdg = std::getenv("XDG_STATE_HOME"); xdg && *xdg) return std::filesystem::path(xdg) / "b3ed";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::filesystem::path(home) / ".local" / "state" / "b3ed";
    // NOLINTEND(concurrency-mt-unsafe)
    return std::nullopt;
#endif
}

std::optional<std::filesystem::path> home_dir() {
#ifdef _WIN32
    return platform::win::environment_path(L"USERPROFILE");
#else
    // NOLINTBEGIN(concurrency-mt-unsafe): окружение читается при запуске, до потоков
    if (const char* home = std::getenv("HOME"); home && *home) return std::filesystem::path(home);
    // NOLINTEND(concurrency-mt-unsafe)
    return std::nullopt;
#endif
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
