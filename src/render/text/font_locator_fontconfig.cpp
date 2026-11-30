// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <fontconfig/fontconfig.h>

#include <algorithm>
#include <memory>
#include <string>

#include "render/text/font_locator.hpp"

namespace b3ed::render {

Result<std::vector<std::string>> list_font_families() {
    if (!FcInit()) return Error{0, "Cannot initialize the system font catalog"};
    const std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)> pattern(FcPatternCreate(),
                                                                          &FcPatternDestroy);
    const std::unique_ptr<FcObjectSet, decltype(&FcObjectSetDestroy)> objects(FcObjectSetCreate(),
                                                                              &FcObjectSetDestroy);
    if (!pattern || !objects || !FcObjectSetAdd(objects.get(), FC_FAMILY))
        return Error{0, "Cannot prepare the system font catalog"};
    const std::unique_ptr<FcFontSet, decltype(&FcFontSetDestroy)> fonts(
        FcFontList(nullptr, pattern.get(), objects.get()), &FcFontSetDestroy);
    if (!fonts) return Error{0, "Cannot read the system font catalog"};
    std::vector<std::string> result;
    for (int i = 0; i < fonts->nfont; ++i) {
        const FcPattern* font =
            fonts->fonts[i];      // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        FcChar8* name = nullptr;  // NOLINT(misc-const-correctness): выходной параметр FcChar8**
        if (FcPatternGetString(font, FC_FAMILY, 0, &name) == FcResultMatch && name)
            result.emplace_back(reinterpret_cast<const char*>(name));
    }
    std::ranges::sort(result);
    const auto duplicates = std::ranges::unique(result);
    result.erase(duplicates.begin(), duplicates.end());
    return result;
}

std::optional<FontFile> find_font(std::string_view query) {
    if (!FcInit()) return std::nullopt;
    const std::string q(query);
    const std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)> pattern(
        FcNameParse(reinterpret_cast<const FcChar8*>(q.c_str())), &FcPatternDestroy);
    if (!pattern) return std::nullopt;
    FcConfigSubstitute(nullptr, pattern.get(), FcMatchPattern);
    FcDefaultSubstitute(pattern.get());

    FcResult result = FcResultNoMatch;
    const std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)> match(
        FcFontMatch(nullptr, pattern.get(), &result), &FcPatternDestroy);
    if (!match || result != FcResultMatch) return std::nullopt;

    FcChar8* file = nullptr;  // NOLINT(misc-const-correctness): FcPatternGetString принимает FcChar8**
    if (FcPatternGetString(match.get(), FC_FILE, 0, &file) != FcResultMatch || !file) return std::nullopt;
    int index = 0;
    FcPatternGetInteger(match.get(), FC_INDEX, 0, &index);
    return FontFile{reinterpret_cast<const char*>(file), index};
}

std::optional<FontFile> find_fallback_font(std::string_view query, char32_t cp) {
    if (!FcInit()) return std::nullopt;
    const std::string q(query);
    const std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)> pattern(
        FcNameParse(reinterpret_cast<const FcChar8*>(q.c_str())), &FcPatternDestroy);
    if (!pattern) return std::nullopt;
    const std::unique_ptr<FcCharSet, decltype(&FcCharSetDestroy)> want(FcCharSetCreate(), &FcCharSetDestroy);
    FcCharSetAddChar(want.get(), cp);
    FcPatternAddCharSet(pattern.get(), FC_CHARSET, want.get());
    FcConfigSubstitute(nullptr, pattern.get(), FcMatchPattern);
    FcDefaultSubstitute(pattern.get());

    FcResult result = FcResultNoMatch;
    const std::unique_ptr<FcFontSet, decltype(&FcFontSetDestroy)> sorted(
        FcFontSort(nullptr, pattern.get(), FcTrue, nullptr, &result), &FcFontSetDestroy);
    if (!sorted) return std::nullopt;
    for (int i = 0; i < sorted->nfont; ++i) {
        const FcPattern* font = sorted->fonts[i];  // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        FcCharSet* charset = nullptr;  // NOLINT(misc-const-correctness): выходной параметр FcCharSet**
        if (FcPatternGetCharSet(font, FC_CHARSET, 0, &charset) != FcResultMatch || !FcCharSetHasChar(charset, cp))
            continue;
        FcChar8* file = nullptr;  // NOLINT(misc-const-correctness): FcPatternGetString принимает FcChar8**
        if (FcPatternGetString(font, FC_FILE, 0, &file) != FcResultMatch || !file) continue;
        int index = 0;
        FcPatternGetInteger(font, FC_INDEX, 0, &index);
        return FontFile{reinterpret_cast<const char*>(file), index};
    }
    return std::nullopt;
}

}  // namespace b3ed::render
