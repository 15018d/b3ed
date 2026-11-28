// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Внутренние помощники файловых операций.

#include <filesystem>
#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "core/result.hpp"

namespace b3ed::fs::detail {

// Общий формат версии для stat пути и fstat открытого дескриптора.
#ifndef _WIN32
std::string file_revision_of(const struct stat& st);
#endif

// Куда реально писать при сохранении в target: символьные ссылки (в том числе
// «висячие» — на ещё не созданный файл) разрешаются, чтобы уцелела сама ссылка.
// Результат — абсолютный путь.
Result<std::filesystem::path> resolve_write_target(const std::filesystem::path& target);

}  // namespace b3ed::fs::detail
