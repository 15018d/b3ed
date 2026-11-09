// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Адреса символов из LSP: ссылки и определения. Разбор не читает файлы;
// кодировка колонок — согласованная с сервером, преобразование — при переходе.

#include <cstddef>
#include <filesystem>
#include <vector>

#include "lsp/protocol.hpp"

namespace b3ed::lsp {

struct Location {
    std::filesystem::path path;
    std::size_t line = 0;
    std::size_t character = 0;
    std::size_t end_line = 0;
    std::size_t end_character = 0;

    friend bool operator==(const Location&, const Location&) = default;
};

// Location | Location[] | LocationLink[] | null. Неверные адреса пропускаются,
// дубликаты удаляются; порядок сервера сохраняется. Поддерживаются только file: URI.
std::vector<Location> parse_locations(const json::Value& result);
// Перевести диапазон в байты открытого документа (включая несохранённые изменения).
OffsetRange location_range(const TextSnapshot& text, const Location& location, Encoding encoding);

}  // namespace b3ed::lsp
