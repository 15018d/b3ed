// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Файловая система глазами редактора: шаблоны исключений (как folder_exclude_patterns /
// file_exclude_patterns в Sublime), сортировка «как у людей», чтение каталога для дерева
// проекта и встроенных диалогов, разбор набранного пути.

#include <filesystem>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "core/result.hpp"

namespace b3ed {

// Шаблон имени: '*' — любая последовательность, '?' — один символ (байт UTF-8 не режется:
// '?' съедает целую кодовую точку). Регистр различается.
bool glob_match(std::string_view pattern, std::string_view name) noexcept;

// Сравнение имён «как у людей»: без учёта регистра ASCII, числа — по значению
// ("file2" < "file10"). <0, 0, >0.
int natural_compare(std::string_view a, std::string_view b) noexcept;

// NOLINTBEGIN(readability-redundant-member-init): явные «= {}» нужны GCC для designated init
struct FileFilter {
    std::vector<std::string> folder_exclude = {};  // имена каталогов (шаблоны)
    std::vector<std::string> file_exclude = {};    // имена файлов (шаблоны)
    bool respect_gitignore = true;                 // только индекс Ctrl+P и рекурсивный поиск
    bool excluded(std::string_view name, bool is_dir) const noexcept;
    friend bool operator==(const FileFilter&, const FileFilter&) = default;
};
// NOLINTEND(readability-redundant-member-init)

struct DirEntry {
    std::string name;  // UTF-8
    bool is_dir = false;
    friend bool operator==(const DirEntry&, const DirEntry&) = default;
};

// Содержимое каталога: без исключённых, каталоги первыми, затем natural_compare.
// Недоступные элементы (нет прав, битая ссылка) пропускаются; недоступный каталог — ошибка.
// NOLINTBEGIN(readability-redundant-member-init)
struct DirectoryReadOptions {
    std::function<bool()> cancelled = {};
    std::size_t max_entries = std::numeric_limits<std::size_t>::max();
    std::size_t max_bytes = std::numeric_limits<std::size_t>::max();
};
// NOLINTEND(readability-redundant-member-init)
Result<std::vector<DirEntry>> list_directory(
    const std::filesystem::path& dir, const FileFilter& filter = FileFilter(), const DirectoryReadOptions& options = {});

// Набранный во встроенном диалоге путь → каталог для показа и начало имени в нём.
// "~" — домашний каталог, относительный путь — от base. "src/ma" → {base/src, "ma"}.
struct PathQuery {
    std::filesystem::path dir;
    std::string name;  // UTF-8, может быть пустым ("src/")
};
PathQuery split_path_query(std::string_view text, const std::filesystem::path& base);

}  // namespace b3ed
