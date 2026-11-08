// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/case_fold.hpp"

#include "core/assert.hpp"
#include "core/utf8.hpp"

namespace b3ed {

char32_t simple_fold(char32_t cp) noexcept {
    if (cp < 0x80) return cp >= U'A' && cp <= U'Z' ? cp + 0x20 : cp;
    // Latin-1: À–Þ кроме ×
    if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7) return cp + 0x20;
    // Latin Extended-A: пары «чётная заглавная / нечётная строчная»...
    if ((cp >= 0x0100 && cp <= 0x012F) || (cp >= 0x0132 && cp <= 0x0137) ||
        (cp >= 0x014A && cp <= 0x0177))
        return cp | 1;
    // ...и «нечётная заглавная / чётная строчная».
    if ((cp >= 0x0139 && cp <= 0x0148) || (cp >= 0x0179 && cp <= 0x017E))
        return (cp & 1) ? cp + 1 : cp;
    if (cp == 0x0178) return 0x00FF;  // Ÿ → ÿ (обе по 2 байта)
    // Греческий: Α–Ω (кроме незанятой U+03A2), Ά Έ Ή Ί Ό Ύ Ώ
    if (cp >= 0x0391 && cp <= 0x03AB && cp != 0x03A2) return cp + 0x20;
    if (cp == 0x0386) return 0x03AC;
    if (cp >= 0x0388 && cp <= 0x038A) return cp + 0x25;
    if (cp == 0x038C) return 0x03CC;
    if (cp == 0x038E || cp == 0x038F) return cp + 0x3F;
    // Кириллица: Ѐ–Џ → ѐ–џ, А–Я → а–я, пары в расширенных блоках
    if (cp >= 0x0400 && cp <= 0x040F) return cp + 0x50;
    if (cp >= 0x0410 && cp <= 0x042F) return cp + 0x20;
    if ((cp >= 0x0460 && cp <= 0x0481) || (cp >= 0x048A && cp <= 0x04BF) ||
        (cp >= 0x04D0 && cp <= 0x052F))
        return cp | 1;
    if (cp >= 0x04C1 && cp <= 0x04CE) return (cp & 1) ? cp + 1 : cp;
    if (cp == 0x04C0) return 0x04CF;
    return cp;
}

void fold_case(std::string& text) {
    char buf[4];
    for (std::size_t i = 0; i < text.size();) {
        const auto b = static_cast<unsigned char>(text[i]);
        if (b < 0x80) {  // быстрый путь для ASCII
            if (b >= 'A' && b <= 'Z') text[i] = static_cast<char>(b + 0x20);
            ++i;
            continue;
        }
        const utf8::Decoded d = utf8::decode(text, i);
        if (d.len > 1) {
            const char32_t f = simple_fold(d.cp);
            if (f != d.cp) {
                const std::size_t n = utf8::encode(f, buf);
                B3ED_ASSERT_MSG(n == d.len, "case folding must preserve UTF-8 length");
                for (std::size_t k = 0; k < n; ++k) text[i + k] = buf[k];
            }
        }
        i += d.len;
    }
}

std::string folded(std::string_view text) {
    std::string s(text);
    fold_case(s);
    return s;
}

}  // namespace b3ed
