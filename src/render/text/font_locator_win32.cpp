// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <cstdlib>
#include <string>

#include "render/text/font_locator.hpp"

namespace b3ed::render {

// TODO(фаза 11): полноценный поиск через DirectWrite (IDWriteFontCollection).
// Пока — стандартные моноширинные шрифты Windows по известным именам файлов.
std::optional<FontFile> find_font(std::string_view query) {
    const char* windir = std::getenv("WINDIR");
    const std::filesystem::path fonts = std::filesystem::path(windir ? windir : "C:\\Windows") / "Fonts";
    const bool mono = query.starts_with("monospace") || query.empty();
    for (const char* name : mono ? std::initializer_list<const char*>{"consola.ttf", "cour.ttf"}
                                 : std::initializer_list<const char*>{"segoeui.ttf", "arial.ttf"}) {
        const auto p = fonts / name;
        std::error_code ec;
        if (std::filesystem::exists(p, ec)) return FontFile{p, 0};
    }
    return std::nullopt;
}

// TODO(фаза 11): системный фолбэк через IDWriteFontFallback::MapCharacters.
std::optional<FontFile> find_fallback_font(std::string_view /*query*/, char32_t /*cp*/) { return std::nullopt; }

}  // namespace b3ed::render
