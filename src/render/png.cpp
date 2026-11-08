// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "render/png.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

#include "core/assert.hpp"

namespace b3ed::render {
namespace {

constexpr std::array<std::uint32_t, 256> make_crc_table() {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t n = 0; n < 256; ++n) {
        std::uint32_t c = n;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320U ^ (c >> 1) : c >> 1;
        t[n] = c;
    }
    return t;
}
constexpr auto kCrcTable = make_crc_table();

std::uint32_t crc32(std::uint32_t crc, std::string_view data) {
    crc = ~crc;
    for (const char ch : data) crc = kCrcTable[(crc ^ static_cast<std::uint8_t>(ch)) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

void put_u32(std::string& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<char>((v >> shift) & 0xFF));
}

void chunk(std::string& out, std::string_view type, std::string_view data) {
    put_u32(out, static_cast<std::uint32_t>(data.size()));
    std::string body(type);
    body.append(data);
    out.append(body);
    put_u32(out, crc32(0, body));
}

}  // namespace

std::string encode_png(int width, int height, std::span<const std::uint8_t> rgba) {
    B3ED_VERIFY(width > 0 && height > 0);
    const auto w = static_cast<std::size_t>(width);
    const auto h = static_cast<std::size_t>(height);
    B3ED_VERIFY(rgba.size() == w * h * 4);

    // Сырые данные: перед каждой строкой — тип фильтра 0 (None).
    std::string raw;
    raw.reserve(h * (1 + (w * 4)));
    for (std::size_t y = 0; y < h; ++y) {
        raw.push_back('\0');
        const auto* row = rgba.data() + (y * w * 4);
        raw.append(reinterpret_cast<const char*>(row), w * 4);
    }

    // zlib-поток: заголовок, stored-блоки по ≤ 65535 байт, Adler-32.
    std::string z{"\x78\x01", 2};
    std::uint32_t a = 1;
    std::uint32_t b = 0;
    for (const char ch : raw) {
        a = (a + static_cast<std::uint8_t>(ch)) % 65521;
        b = (b + a) % 65521;
    }
    for (std::size_t pos = 0; pos < raw.size() || pos == 0;) {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - pos);
        const bool last = pos + n >= raw.size();
        z.push_back(last ? '\x01' : '\x00');
        const auto len = static_cast<std::uint16_t>(n);
        const auto nlen = static_cast<std::uint16_t>(~len);
        z.push_back(static_cast<char>(len & 0xFF));
        z.push_back(static_cast<char>(len >> 8));
        z.push_back(static_cast<char>(nlen & 0xFF));
        z.push_back(static_cast<char>(nlen >> 8));
        z.append(raw, pos, n);
        pos += n;
        if (last) break;
    }
    put_u32(z, (b << 16) | a);

    std::string png{"\x89PNG\r\n\x1a\n", 8};
    std::string ihdr;
    put_u32(ihdr, static_cast<std::uint32_t>(width));
    put_u32(ihdr, static_cast<std::uint32_t>(height));
    ihdr.append({'\x08', '\x06', '\x00', '\x00', '\x00'});  // 8 бит, RGBA, deflate, фильтры, без interlace
    chunk(png, "IHDR", ihdr);
    chunk(png, "IDAT", z);
    chunk(png, "IEND", {});
    return png;
}

}  // namespace b3ed::render
