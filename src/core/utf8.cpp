// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/utf8.hpp"

#include <cerrno>
#include <cstring>

namespace b3ed::utf8 {

Decoded decode(std::string_view s, std::size_t pos) noexcept {
    const auto at = [&](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    const std::size_t n = s.size();
    if (pos >= n) return {kReplacement, 0};

    const unsigned char b0 = at(pos);
    if (b0 < 0x80) return {b0, 1};

    std::size_t len = 0;
    char32_t cp = 0;
    char32_t min = 0;
    if ((b0 & 0xE0) == 0xC0)      { len = 2; cp = b0 & 0x1Fu; min = 0x80; }
    else if ((b0 & 0xF0) == 0xE0) { len = 3; cp = b0 & 0x0Fu; min = 0x800; }
    else if ((b0 & 0xF8) == 0xF0) { len = 4; cp = b0 & 0x07u; min = 0x10000; }
    else return {kReplacement, 1};

    if (pos + len > n) return {kReplacement, 1};
    for (std::size_t i = 1; i < len; ++i) {
        const unsigned char b = at(pos + i);
        if (!is_continuation(b)) return {kReplacement, 1};
        cp = (cp << 6) | (b & 0x3Fu);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        return {kReplacement, 1};
    return {cp, static_cast<uint8_t>(len)};
}

std::size_t encode(char32_t cp, char out[4]) noexcept {
    const auto b = [](char32_t v) { return static_cast<char>(static_cast<unsigned char>(v)); };
    if (cp < 0x80) { out[0] = b(cp); return 1; }
    if (cp < 0x800) {
        out[0] = b(0xC0 | (cp >> 6));
        out[1] = b(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp >= 0xD800 && cp <= 0xDFFF) return 0;
    if (cp < 0x10000) {
        out[0] = b(0xE0 | (cp >> 12));
        out[1] = b(0x80 | ((cp >> 6) & 0x3F));
        out[2] = b(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp <= 0x10FFFF) {
        out[0] = b(0xF0 | (cp >> 18));
        out[1] = b(0x80 | ((cp >> 12) & 0x3F));
        out[2] = b(0x80 | ((cp >> 6) & 0x3F));
        out[3] = b(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

void append(std::string& s, char32_t cp) {
    char buf[4];
    std::size_t n = encode(cp, buf);
    if (n == 0) n = encode(kReplacement, buf);
    s.append(buf, n);
}

bool is_valid(std::string_view s) noexcept {
    return is_valid(s, {}).value();
}

Result<bool> is_valid(std::string_view s, const std::function<bool()>& cancelled) {
    std::size_t checkpoint = 0;
    for (std::size_t i = 0; i < s.size();) {
        if (i >= checkpoint) {
            if (cancelled && cancelled()) return Error{ECANCELED, "Validation cancelled"};
            checkpoint = i + 65536;
        }
        // Быстрый путь: 8 байт ASCII за раз (исходный код почти целиком ASCII).
        if (i + 8 <= s.size()) {
            std::uint64_t word = 0;
            std::memcpy(&word, s.data() + i, 8);
            if ((word & 0x8080808080808080ULL) == 0) {
                i += 8;
                continue;
            }
        }
        const Decoded d = decode(s, i);
        // U+FFFD, честно закодированный в тексте, занимает 3 байта — это валидно.
        if (d.cp == kReplacement && d.len == 1) return false;
        i += d.len;
    }
    return true;
}

std::size_t length(std::string_view s) noexcept {
    std::size_t count = 0;
    for (std::size_t i = 0; i < s.size(); i += decode(s, i).len) ++count;
    return count;
}

std::size_t utf16_length(std::string_view s) noexcept {
    std::size_t units = 0;
    for (std::size_t i = 0; i < s.size();) {
        const Decoded d = decode(s, i);
        units += d.cp >= 0x10000 ? 2 : 1;
        i += d.len;
    }
    return units;
}

}  // namespace b3ed::utf8
