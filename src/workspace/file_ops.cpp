// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/file_ops.hpp"

#include <algorithm>
#include <format>
#include <iterator>

#include "platform/fs.hpp"

namespace b3ed::file_ops {
namespace {

namespace stdfs = std::filesystem;

Error exists_error(const stdfs::path& p) { return Error{fs::kErrorExists, std::format("'{}' already exists", fs::to_utf8(p))}; }

Error fs_error(const std::error_code& ec, std::string_view what, const stdfs::path& p) {
    return Error{ec.value(), std::format("{} '{}': {}", what, fs::to_utf8(p), ec.message())};
}

bool present(const stdfs::path& p) {
    std::error_code ec;
    return stdfs::exists(stdfs::symlink_status(p, ec));
}

Status create_parents(const stdfs::path& p) {
    if (const auto status = fs::check_path_support(p); !status) return status;
    std::error_code ec;
    stdfs::create_directories(p.parent_path(), ec);
    if (ec) return fs_error(ec, "cannot create", p.parent_path());
    return {};
}

// p внутри dir (или совпадает) — по компонентам нормализованных путей.
bool within(const stdfs::path& p, const stdfs::path& dir) {
    const stdfs::path a = p.lexically_normal();
    const stdfs::path b = dir.lexically_normal();
    auto ai = a.begin();
    for (auto bi = b.begin(); bi != b.end(); ++bi, ++ai) {
        if (bi->empty() && std::next(bi) == b.end()) break;  // завершающий разделитель
        if (ai == a.end() || *ai != *bi) return false;
    }
    return true;
}

}  // namespace

Result<stdfs::path> resolve_name(const stdfs::path& base, std::string_view typed) {
    std::string_view name = typed;
    while (!name.empty() && (name.back() == ' ')) name.remove_suffix(1);
    while (!name.empty() && (name.front() == ' ')) name.remove_prefix(1);
    if (name.empty()) return Error{0, "Type a name"};
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
#ifdef _WIN32
        const bool bad = u < 32 || std::string_view("<>\"|?*").find(c) != std::string_view::npos;
#else
        const bool bad = u == 0;
#endif
        if (bad) return Error{0, std::format("A file name cannot contain '{}'", u < 0x20 ? std::string("\\x") + std::format("{:02x}", u) : std::string(1, c))};
    }
    // Последний компонент — до нормализации: "x/.." после неё стал бы именем родителя.
    std::string_view trimmed = name;
    const auto separator = [](char c) {
#ifdef _WIN32
        return c == '/' || c == '\\';
#else
        return c == '/';
#endif
    };
    while (trimmed.size() > 1 && separator(trimmed.back())) trimmed.remove_suffix(1);
    const stdfs::path typed_path = fs::from_utf8(trimmed);
    if (const auto status = fs::check_path_support(typed_path); !status) return status.error();
#ifdef _WIN32
    if (const auto colon = trimmed.find(':'); colon != std::string_view::npos &&
        (colon != 1 || !typed_path.is_absolute() || trimmed.find(':', colon + 1) != std::string_view::npos))
        return Error{0, "A file name cannot contain ':'"};
#endif
    const stdfs::path last = typed_path.filename();
    if (last.empty() || last == "." || last == "..") return Error{0, std::format("'{}' is not a valid name", name)};
    return (typed_path.is_absolute() ? typed_path : base / typed_path).lexically_normal();
}

Status create_file(const stdfs::path& path) {
    if (auto st = create_parents(path); !st) return st;
    return fs::create_new_file(path);
}

Status create_folder(const stdfs::path& path) {
    if (const auto status = fs::check_path_support(path); !status) return status;
    if (present(path)) return exists_error(path);
    std::error_code ec;
    stdfs::create_directories(path, ec);
    if (ec) return fs_error(ec, "cannot create", path);
    return {};
}

Status duplicate(const stdfs::path& from, const stdfs::path& to) {
    if (const auto status = fs::check_path_support(from); !status) return status;
    if (const auto status = fs::check_path_support(to); !status) return status;
    if (present(to)) return exists_error(to);
    if (within(to, from)) return Error{0, std::format("Cannot copy '{}' into itself", fs::to_utf8(from.filename()))};
    if (auto st = create_parents(to); !st) return st;
    std::error_code ec;
    stdfs::copy(from, to, stdfs::copy_options::recursive | stdfs::copy_options::copy_symlinks, ec);
    if (ec) return fs_error(ec, "cannot copy", from);
    return {};
}

Status move(const stdfs::path& from, const stdfs::path& to) {
    if (const auto status = fs::check_path_support(from); !status) return status;
    if (const auto status = fs::check_path_support(to); !status) return status;
    if (from.lexically_normal() == to.lexically_normal()) return {};
    if (within(to, from)) return Error{0, std::format("Cannot move '{}' into itself", fs::to_utf8(from.filename()))};
    if (present(to)) return exists_error(to);
    if (auto st = create_parents(to); !st) return st;
    return fs::rename_no_replace(from, to);
}

stdfs::path copy_name(const stdfs::path& path) {
    const stdfs::path dir = path.parent_path();
    // Каталог или файл без расширения — суффикс в конце; иначе — перед расширением.
    std::error_code ec;
    const bool is_dir = stdfs::is_directory(path, ec);
    const std::string stem = fs::to_utf8(is_dir ? path.filename() : path.stem());
    const std::string ext = is_dir ? std::string() : fs::to_utf8(path.extension());
    for (int n = 1;; ++n) {
        const std::string name = n == 1 ? std::format("{} copy{}", stem, ext) : std::format("{} copy {}{}", stem, n, ext);
        stdfs::path candidate = dir / fs::from_utf8(name);
        if (!present(candidate)) return candidate;
    }
}

std::optional<stdfs::path> relocated(const stdfs::path& p, const stdfs::path& from, const stdfs::path& to) {
    if (!within(p, from)) return std::nullopt;
    const stdfs::path rest = p.lexically_normal().lexically_relative(from.lexically_normal());
    if (rest.empty() || rest == ".") return to.lexically_normal();
    return (to / rest).lexically_normal();
}

}  // namespace b3ed::file_ops
