// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Набор шрифтов: основной + запасные для символов, которых в основном нет
// (CJK, иврит, иконки, математика, ...). Запасные ищутся через ОС и загружаются
// лениво, при первой встрече символа; результат (в т. ч. «нигде нет») кешируется.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/result.hpp"
#include "render/text/font.hpp"

namespace b3ed::render {

class FontSet {
public:
    using Index = std::uint16_t;  // 0 — основной шрифт

    // query — как для find_font (имя семейства) или путь к файлу шрифта.
    static Result<FontSet> load(const std::string& query, float size_px);

    const Font& primary() const noexcept { return *fonts_.front(); }
    const Font& font(Index i) const noexcept { return *fonts_[i]; }
    std::size_t size() const noexcept { return fonts_.size(); }
    float size_px() const noexcept { return size_px_; }

    // Шрифт для кодовой точки: основной, если в нём есть глиф; иначе — запасной;
    // если символа нет нигде — основной (нарисует .notdef).
    Index font_for(char32_t cp);

    // Принудительно добавить запасной шрифт (тесты, настройки пользователя).
    Status add_fallback(const std::filesystem::path& path, int face_index = 0);

private:
    FontSet() = default;
    Index load_fallback(char32_t cp);

    std::string query_;
    float size_px_ = 0;
    std::vector<std::unique_ptr<Font>> fonts_;  // unique_ptr: адреса шрифтов стабильны
    std::unordered_map<std::string, Index> by_path_;
    std::unordered_map<char32_t, Index> by_cp_;
};

}  // namespace b3ed::render
