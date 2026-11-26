// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "render/png.hpp"

using namespace b3ed;

namespace {

std::uint32_t be32(const std::string& s, std::size_t at) {
    return (std::uint32_t{static_cast<std::uint8_t>(s[at])} << 24) |
           (std::uint32_t{static_cast<std::uint8_t>(s[at + 1])} << 16) |
           (std::uint32_t{static_cast<std::uint8_t>(s[at + 2])} << 8) | static_cast<std::uint8_t>(s[at + 3]);
}

std::uint32_t crc32(std::string_view data) {
    std::uint32_t c = 0xFFFFFFFFU;
    for (char ch : data) {
        c ^= static_cast<std::uint8_t>(ch);
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320U ^ (c >> 1) : c >> 1;
    }
    return ~c;
}

// Разбирает PNG из encode_png: проверяет сигнатуру, CRC чанков и возвращает
// пиксели из stored-deflate (наш кодировщик не сжимает).
std::vector<std::uint8_t> decode(const std::string& png, int& w, int& h) {
    REQUIRE(png.substr(0, 8) == std::string("\x89PNG\r\n\x1a\n", 8));
    std::string idat;
    for (std::size_t i = 8; i < png.size();) {
        const std::uint32_t len = be32(png, i);
        const std::string type = png.substr(i + 4, 4);
        const std::string body = png.substr(i + 8, len);
        REQUIRE(be32(png, i + 8 + len) == crc32(type + body));
        if (type == "IHDR") {
            w = static_cast<int>(be32(body, 0));
            h = static_cast<int>(be32(body, 4));
        }
        if (type == "IDAT") idat += body;
        i += 12 + len;
    }
    // zlib: 2 байта заголовка, stored-блоки, Adler-32.
    std::string raw;
    std::size_t p = 2;
    for (;;) {
        const bool last = (idat[p] & 1) != 0;
        const std::size_t n = static_cast<std::uint8_t>(idat[p + 1]) | (std::size_t{static_cast<std::uint8_t>(idat[p + 2])} << 8);
        const std::size_t nn = static_cast<std::uint8_t>(idat[p + 3]) | (std::size_t{static_cast<std::uint8_t>(idat[p + 4])} << 8);
        REQUIRE((n ^ nn) == 0xFFFF);
        raw.append(idat, p + 5, n);
        p += 5 + n;
        if (last) break;
    }
    std::uint32_t a = 1, b = 0;
    for (char ch : raw) {
        a = (a + static_cast<std::uint8_t>(ch)) % 65521;
        b = (b + a) % 65521;
    }
    REQUIRE(be32(idat, p) == ((b << 16) | a));

    std::vector<std::uint8_t> px;
    const auto row = static_cast<std::size_t>(w) * 4;
    for (std::size_t y = 0; y < static_cast<std::size_t>(h); ++y) {
        REQUIRE(raw[y * (row + 1)] == '\0');  // фильтр None
        px.insert(px.end(), raw.begin() + static_cast<std::ptrdiff_t>((y * (row + 1)) + 1),
                  raw.begin() + static_cast<std::ptrdiff_t>((y + 1) * (row + 1)));
    }
    return px;
}

}  // namespace

TEST_CASE("png: roundtrip small and multi-block images") {
    for (const auto& [w, h] : {std::pair{1, 1}, std::pair{3, 2}, std::pair{200, 150}}) {
        std::vector<std::uint8_t> px(static_cast<std::size_t>(w * h * 4));
        for (std::size_t i = 0; i < px.size(); ++i) px[i] = static_cast<std::uint8_t>((i * 7) ^ (i >> 3));
        const std::string png = render::encode_png(w, h, px);
        int dw = 0, dh = 0;
        CHECK(decode(png, dw, dh) == px);  // 200x150x4 > 64 КБ — несколько stored-блоков
        CHECK(dw == w);
        CHECK(dh == h);
    }
}
