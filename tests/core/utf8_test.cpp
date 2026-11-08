// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include "core/utf8.hpp"

using namespace b3ed;

TEST_CASE("utf8: decode ascii and multibyte") {
    const std::string s = "a\xD0\xAF\xE2\x82\xAC\xF0\x9F\x98\x80";  // a, Я, €, 😀
    auto d = utf8::decode(s, 0);
    CHECK(d.cp == U'a');  CHECK(d.len == 1);
    d = utf8::decode(s, 1);
    CHECK(d.cp == U'Я');  CHECK(d.len == 2);
    d = utf8::decode(s, 3);
    CHECK(d.cp == U'€');  CHECK(d.len == 3);
    d = utf8::decode(s, 6);
    CHECK(d.cp == U'\U0001F600'); CHECK(d.len == 4);
    CHECK(utf8::length(s) == 4);
    CHECK(utf8::utf16_length(s) == 5);  // эмодзи = суррогатная пара
}

TEST_CASE("utf8: invalid sequences become U+FFFD with len 1") {
    for (std::string bad : {std::string("\xC0\xAF"),          // overlong '/'
                            std::string("\xED\xA0\x80"),      // суррогат
                            std::string("\xF4\x90\x80\x80"),  // > U+10FFFF
                            std::string("\xE2\x82"),          // обрыв
                            std::string("\x80"),              // одиночное продолжение
                            std::string("\xFF")}) {
        auto d = utf8::decode(bad, 0);
        CHECK(d.cp == utf8::kReplacement);
        CHECK(d.len == 1);
        CHECK_FALSE(utf8::is_valid(bad));
    }
    CHECK(utf8::is_valid("\xEF\xBF\xBD"));  // настоящий U+FFFD валиден
}

TEST_CASE("utf8: encode/decode roundtrip") {
    for (char32_t cp : {U'\0', U'\x7F', U'\x80', U'߿', U'ࠀ', U'￿',
                        U'\U00010000', U'\U0010FFFF'}) {
        std::string s;
        utf8::append(s, cp);
        auto d = utf8::decode(s, 0);
        CHECK(d.cp == cp);
        CHECK(d.len == s.size());
    }
    char buf[4];
    CHECK(utf8::encode(0xD800, buf) == 0);
    CHECK(utf8::encode(0x110000, buf) == 0);
}

TEST_CASE("utf8: is_valid fast ASCII path does not skip invalid bytes") {
    for (std::size_t prefix = 0; prefix < 24; ++prefix) {
        std::string s(prefix, 'a');
        CHECK(utf8::is_valid(s));
        s += "\xFF";
        s += std::string(9, 'b');
        CHECK_FALSE(utf8::is_valid(s));  // плохой байт на любой позиции относительно 8-байтового блока
        std::string ok(prefix, 'a');
        ok += "\xD0\xAF";  // «Я» сразу после ASCII-блока
        ok += std::string(9, 'b');
        CHECK(utf8::is_valid(ok));
    }
}
