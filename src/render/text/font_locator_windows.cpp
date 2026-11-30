// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// DirectWrite выбирает установленные семейства; FreeType/HarfBuzz читают их файлы.
#include <dwrite.h>

#include <algorithm>
#include <vector>

#include "platform/windows.hpp"
#include "render/text/font_locator.hpp"

namespace b3ed::render {
namespace {
template <class T>
class Com {
public:
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    Com(Com&&) = delete;
    Com& operator=(Com&&) = delete;
    T* value = nullptr;
    ~Com() {
        if (value) value->Release();
    }
    T* operator->() const { return value; }
};
struct Query {
    std::wstring family;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
};
Query parse_query(std::string_view text) {
    Query query;
    const auto colon = text.find(':');
    auto family = text.substr(0, colon);
    if (family == "monospace")
        family = "Consolas";
    else if (family == "sans-serif")
        family = "Segoe UI";
    else if (family == "serif")
        family = "Times New Roman";
    const auto wide = platform::win::wide(family);
    if (wide) query.family = *wide;
    if (colon != std::string_view::npos) {
        const auto style = text.substr(colon + 1);
        if (style.find("bold") != std::string_view::npos) query.weight = DWRITE_FONT_WEIGHT_BOLD;
        if (style.find("italic") != std::string_view::npos) query.style = DWRITE_FONT_STYLE_ITALIC;
    }
    return query;
}
std::optional<FontFile> font_file(IDWriteFont* font) {
    Com<IDWriteFontFace> face;
    if (FAILED(font->CreateFontFace(&face.value))) return std::nullopt;
    UINT32 count = 0;
    if (FAILED(face->GetFiles(&count, nullptr)) || count != 1) return std::nullopt;
    Com<IDWriteFontFile> file;
    if (FAILED(face->GetFiles(&count, &file.value))) return std::nullopt;
    Com<IDWriteFontFileLoader> loader;
    if (FAILED(file->GetLoader(&loader.value))) return std::nullopt;
    Com<IDWriteLocalFontFileLoader> local;
    if (FAILED(loader->QueryInterface(__uuidof(IDWriteLocalFontFileLoader),
                                      reinterpret_cast<void**>(&local.value))))
        return std::nullopt;
    const void* key = nullptr;
    UINT32 key_size = 0;
    UINT32 size = 0;
    if (FAILED(file->GetReferenceKey(&key, &key_size)) ||
        FAILED(local->GetFilePathLengthFromKey(key, key_size, &size)))
        return std::nullopt;
    std::wstring path(static_cast<std::size_t>(size) + 1, L'\0');
    if (FAILED(local->GetFilePathFromKey(key, key_size, path.data(), size + 1)))
        return std::nullopt;
    path.resize(size);
    return FontFile{std::filesystem::path(path), static_cast<int>(face->GetIndex())};
}
std::optional<FontFile> locate(std::string_view text, std::optional<char32_t> codepoint) {
    Com<IDWriteFactory> factory;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&factory.value))))
        return std::nullopt;
    Com<IDWriteFontCollection> collection;
    if (FAILED(factory->GetSystemFontCollection(&collection.value))) return std::nullopt;
    const auto query = parse_query(text);
    UINT32 preferred = 0;
    BOOL exists = FALSE;
    collection->FindFamilyName(query.family.c_str(), &preferred, &exists);
    const auto try_family = [&](UINT32 index) -> std::optional<FontFile> {
        Com<IDWriteFontFamily> family;
        if (FAILED(collection->GetFontFamily(index, &family.value))) return std::nullopt;
        Com<IDWriteFont> font;
        if (FAILED(family->GetFirstMatchingFont(query.weight, DWRITE_FONT_STRETCH_NORMAL,
                                                query.style, &font.value)))
            return std::nullopt;
        if (codepoint) {
            BOOL has = FALSE;
            if (FAILED(font->HasCharacter(static_cast<UINT32>(*codepoint), &has)) || !has)
                return std::nullopt;
        }
        return font_file(font.value);
    };
    if (exists)
        if (auto result = try_family(preferred)) return result;
    if (text.substr(0, text.find(':')) == "monospace") {
        // На минимальных системах и в Wine Consolas может отсутствовать.
        for (const auto* name :
             {L"Cascadia Mono", L"Lucida Console", L"Courier New", L"DejaVu Sans Mono"}) {
            if (SUCCEEDED(collection->FindFamilyName(name, &preferred, &exists)) && exists)
                if (auto result = try_family(preferred)) return result;
        }
    }
    if (!codepoint) return std::nullopt;
    for (UINT32 i = 0; i < collection->GetFontFamilyCount(); ++i)
        if (auto result = try_family(i)) return result;
    return std::nullopt;
}
}  // namespace
Result<std::vector<std::string>> list_font_families() {
    Com<IDWriteFactory> factory;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&factory.value))))
        return Error{0, "Cannot initialize the system font catalog"};
    Com<IDWriteFontCollection> collection;
    if (FAILED(factory->GetSystemFontCollection(&collection.value)))
        return Error{0, "Cannot read the system font catalog"};
    std::vector<std::string> result;
    for (UINT32 i = 0; i < collection->GetFontFamilyCount(); ++i) {
        Com<IDWriteFontFamily> family;
        Com<IDWriteLocalizedStrings> names;
        if (FAILED(collection->GetFontFamily(i, &family.value)) ||
            FAILED(family->GetFamilyNames(&names.value)))
            continue;
        UINT32 index = 0;
        BOOL exists = FALSE;
        names->FindLocaleName(L"en-us", &index, &exists);
        if (!exists) index = 0;
        UINT32 length = 0;
        if (FAILED(names->GetStringLength(index, &length))) continue;
        std::wstring name(static_cast<std::size_t>(length) + 1, L'\0');
        if (FAILED(names->GetString(index, name.data(), length + 1))) continue;
        name.resize(length);
        result.push_back(platform::win::utf8(name));
    }
    std::ranges::sort(result);
    const auto duplicates = std::ranges::unique(result);
    result.erase(duplicates.begin(), duplicates.end());
    return result;
}
std::optional<FontFile> find_font(std::string_view query) {
    return locate(query, {});
}
std::optional<FontFile> find_fallback_font(std::string_view query, char32_t cp) {
    return locate(query, cp);
}
}  // namespace b3ed::render
