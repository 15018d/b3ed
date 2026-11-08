// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Поиск файлов шрифтов по имени семейства — средствами ОС
// (Linux: fontconfig; Windows: каталог шрифтов системы).

#include <filesystem>
#include <optional>
#include <string_view>

namespace b3ed::render {

struct FontFile {
    std::filesystem::path path;
    int face_index = 0;  // номер начертания внутри .ttc-коллекции
};

// Лучшее совпадение для запроса ("monospace", "JetBrains Mono:bold", ...).
std::optional<FontFile> find_font(std::string_view query);

// Шрифт, в котором ЕСТЬ символ cp, — ближайший по стилю к query. nullopt, если такого
// шрифта в системе нет (fontconfig в этом случае всё равно предлагает «лучший» шрифт —
// мы проверяем фактическое покрытие).
std::optional<FontFile> find_fallback_font(std::string_view query, char32_t cp);

}  // namespace b3ed::render
