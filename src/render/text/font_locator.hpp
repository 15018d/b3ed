// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Поиск файлов шрифтов по имени семейства: fontconfig на Linux, DirectWrite на Windows.

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/result.hpp"

namespace b3ed::render {

struct FontFile {
    std::filesystem::path path;
    int face_index = 0;  // номер начертания внутри .ttc-коллекции
};

// Лучшее совпадение для запроса ("monospace", "JetBrains Mono:bold", ...).
std::optional<FontFile> find_font(std::string_view query);
// Установленные семейства без повторов. Каталог ОС читается только в фоне.
Result<std::vector<std::string>> list_font_families();

// Шрифт, в котором ЕСТЬ символ cp, — ближайший по стилю к query. nullopt, если такого
// шрифта в системе нет (fontconfig в этом случае всё равно предлагает «лучший» шрифт —
// мы проверяем фактическое покрытие).
std::optional<FontFile> find_fallback_font(std::string_view query, char32_t cp);

}  // namespace b3ed::render
