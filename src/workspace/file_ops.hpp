// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Операции с файлами дерева проекта: разбор введённого имени, создание файла и каталога,
// дублирование, переименование и перемещение. Ничего не перезаписывают (цель есть —
// ошибка fs::kErrorExists): потерять файл из-за опечатки в имени нельзя. Без UI.

#include <filesystem>
#include <optional>
#include <string_view>

#include "core/result.hpp"

namespace b3ed::file_ops {

// Путь для набранного имени: относительно каталога base ("sub/x.txt" — с подкаталогами,
// абсолютный путь — как есть, "~" не раскрывается). Ошибка: пустое имя, "." и ".." как
// имя, символы, недопустимые в именах файлов (Windows: <>:"|?* и управляющие).
Result<std::filesystem::path> resolve_name(const std::filesystem::path& base, std::string_view typed);

// Создать пустой файл / каталог (недостающие каталоги пути создаются).
Status create_file(const std::filesystem::path& path);
Status create_folder(const std::filesystem::path& path);
// Копия файла или каталога (рекурсивно, ссылки — как ссылки).
Status duplicate(const std::filesystem::path& from, const std::filesystem::path& to);
// Переименовать/переместить (недостающие каталоги цели создаются). Каталог — не в себя.
Status move(const std::filesystem::path& from, const std::filesystem::path& to);

// Свободное имя для копии рядом: "a.txt" → "a copy.txt", "a copy 2.txt", ...
std::filesystem::path copy_name(const std::filesystem::path& path);
// Где окажется p после перемещения from → to (p — сам from или путь внутри него);
// nullopt — перемещение p не затрагивает.
std::optional<std::filesystem::path> relocated(const std::filesystem::path& p, const std::filesystem::path& from,
                                               const std::filesystem::path& to);

}  // namespace b3ed::file_ops
