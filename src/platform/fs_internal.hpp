// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Внутренние помощники fs, общие для POSIX- и Win32-реализаций.

#include <filesystem>

#include "core/result.hpp"

namespace b3ed::fs::detail {

// Куда реально писать при сохранении в target: символьные ссылки (в том числе
// «висячие» — на ещё не созданный файл) разрешаются, чтобы уцелела сама ссылка.
// Результат — абсолютный путь.
Result<std::filesystem::path> resolve_write_target(const std::filesystem::path& target);

}  // namespace b3ed::fs::detail
