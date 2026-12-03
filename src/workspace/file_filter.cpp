// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/file_filter.hpp"

#include <algorithm>
#include <format>

#include "core/utf8.hpp"
#include "platform/fs.hpp"

namespace b3ed {
namespace {

constexpr char fold(char c) noexcept { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

// Длина кодовой точки UTF-8 по первому байту (невалидный — 1 байт).
std::size_t cp_len(std::string_view s, std::size_t i) noexcept { return std::max<std::size_t>(1, utf8::decode(s, i).len); }

}  // namespace

bool glob_match(std::string_view pattern, std::string_view name) noexcept {
    // Классический жадный алгоритм с откатом к последней '*': O(|p|·|n|) в худшем случае.
    std::size_t p = 0;
    std::size_t n = 0;
    std::size_t star = std::string_view::npos;
    std::size_t star_n = 0;
    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            star_n = n;
        } else if (p < pattern.size() && pattern[p] == '?') {
            ++p;
            n += cp_len(name, n);
        } else if (p < pattern.size() && pattern[p] == name[n]) {
            ++p;
            ++n;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            star_n += cp_len(name, star_n);
            n = star_n;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

int natural_compare(std::string_view a, std::string_view b) noexcept {
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < a.size() && j < b.size()) {
        if (is_digit(a[i]) && is_digit(b[j])) {
            // Числа: сначала без ведущих нулей по длине, затем по цифрам.
            std::size_t ie = i;
            std::size_t je = j;
            while (ie < a.size() && is_digit(a[ie])) ++ie;
            while (je < b.size() && is_digit(b[je])) ++je;
            std::size_t is = i;
            std::size_t js = j;
            while (is + 1 < ie && a[is] == '0') ++is;
            while (js + 1 < je && b[js] == '0') ++js;
            if (ie - is != je - js) return ie - is < je - js ? -1 : 1;
            if (const int c = a.substr(is, ie - is).compare(b.substr(js, je - js)); c != 0) return c < 0 ? -1 : 1;
            i = ie;
            j = je;
            continue;
        }
        const char ca = fold(a[i]);
        const char cb = fold(b[j]);
        if (ca != cb) return static_cast<unsigned char>(ca) < static_cast<unsigned char>(cb) ? -1 : 1;
        ++i;
        ++j;
    }
    if (i < a.size()) return 1;
    if (j < b.size()) return -1;
    const int c = a.compare(b);  // при равенстве без регистра — стабильный порядок по байтам
    return static_cast<int>(c > 0) - static_cast<int>(c < 0);
}

bool FileFilter::excluded(std::string_view name, bool is_dir) const noexcept {
    if (fs::AtomicFile::is_temporary_name(name)) return true;
    const auto& patterns = is_dir ? folder_exclude : file_exclude;
    return std::ranges::any_of(patterns, [&](const std::string& p) { return glob_match(p, name); });
}

Result<std::vector<DirEntry>> list_directory(const std::filesystem::path& dir, const FileFilter& filter,
                                             const DirectoryReadOptions& options) {
    if (const auto status = fs::check_path_support(dir); !status) return status.error();
    std::error_code ec;
    std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) return Error{ec.value(), std::format("{}: {}", fs::to_utf8(dir), ec.message())};
    std::vector<DirEntry> out;
    std::size_t bytes = 0;
    for (const std::filesystem::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) break;
        if (options.cancelled && options.cancelled()) return Error{0, "Directory reading cancelled"};
        std::error_code type_ec;
        const bool is_dir = it->is_directory(type_ec);  // по ссылке — тип цели
        if (type_ec) continue;
        std::string name = fs::to_utf8(it->path().filename());
        if (filter.excluded(name, is_dir)) continue;
        const auto entry_bytes = sizeof(DirEntry) + name.capacity() + 1;
        if (out.size() >= options.max_entries || entry_bytes > options.max_bytes - bytes)
            return Error{0, "Directory is too large to display"};
        bytes += entry_bytes;
        out.push_back({std::move(name), is_dir});
    }
    if (ec) return Error{ec.value(), std::format("{}: {}", fs::to_utf8(dir), ec.message())};
    std::ranges::sort(out, [](const DirEntry& a, const DirEntry& b) {
        if (a.is_dir != b.is_dir) return a.is_dir;
        return natural_compare(a.name, b.name) < 0;
    });
    return out;
}

PathQuery split_path_query(std::string_view text, const std::filesystem::path& base) {
    std::string t(text);
#ifdef _WIN32
    std::ranges::replace(t, '\\', '/');
#endif
    if (t == "~" || t.starts_with("~/")) {
        if (const auto home = fs::home_dir()) t = fs::to_generic_utf8(*home) + (t.size() > 1 ? t.substr(1) : std::string("/"));
    }
    // Последний разделитель отделяет каталог от начала имени.
    const std::size_t sep = t.find_last_of('/');
    std::filesystem::path dir;
    std::string name;
    if (sep == std::string::npos) {
        dir = base;
        name = t;
    } else {
        const std::string dir_text = t.substr(0, sep + 1);
        dir = fs::from_utf8(dir_text);
        name = t.substr(sep + 1);
        if (fs::check_path_support(dir) && dir.is_relative()) dir = base / dir;
    }
    if (!fs::check_path_support(dir)) return {std::move(dir), std::move(name)};
    dir = dir.lexically_normal();
    if (!dir.has_filename() && dir.has_relative_path()) dir = dir.parent_path();  // "a/b/" → "a/b"
    return {std::move(dir), std::move(name)};
}

}  // namespace b3ed
