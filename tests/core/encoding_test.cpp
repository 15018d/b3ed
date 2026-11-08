// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <string>

#include "core/encoding.hpp"
#include "core/utf8.hpp"

using namespace b3ed;
using namespace std::string_literals;

namespace {

std::string encode_all(std::string_view utf8, Encoding to, bool* lossy = nullptr) {
    Utf8Encoder enc(to);
    std::string out;
    enc.feed(utf8, out);
    enc.finish(out);
    if (lossy) *lossy = enc.lossy();
    return out;
}

// «aЯ€😀» в UTF-16 LE
const std::string kUtf8 = "a\xD0\xAF\xE2\x82\xAC\xF0\x9F\x98\x80";
const std::string kUtf16LE = "a\0\x2F\x04\xAC\x20\x3D\xD8\x00\xDE"s;

std::string swap_bytes(std::string s) {
    for (std::size_t i = 0; i + 1 < s.size(); i += 2) std::swap(s[i], s[i + 1]);
    return s;
}

}  // namespace

TEST_CASE("encoding: BOM detection") {
    CHECK(detect_encoding("\xEF\xBB\xBFhi").encoding == Encoding::Utf8);
    CHECK(detect_encoding("\xEF\xBB\xBFhi").bom);
    CHECK(detect_encoding("\xFF\xFEh\0"s).encoding == Encoding::Utf16LE);
    CHECK(detect_encoding("\xFE\xFF\0h"s).encoding == Encoding::Utf16BE);
    CHECK_FALSE(detect_encoding("plain").bom);
    CHECK_FALSE(detect_encoding("").bom);
    CHECK(detect_encoding("\xEF\xBB").encoding == Encoding::Utf8);  // обрывок BOM — не BOM
    CHECK_FALSE(detect_encoding("\xEF\xBB").bom);
}

TEST_CASE("encoding: binary heuristic") {
    CHECK_FALSE(looks_binary("hello\nworld"));
    CHECK(looks_binary("ELF\0\x01"s));
    CHECK_FALSE(looks_binary(std::string(9000, 'a') + '\0'));  // NUL за пределами окна
}

TEST_CASE("encoding: UTF-16 decode") {
    auto r = decode_to_utf8(kUtf16LE, Encoding::Utf16LE);
    CHECK(r.utf8 == kUtf8);
    CHECK_FALSE(r.lossy);

    r = decode_to_utf8(swap_bytes(kUtf16LE), Encoding::Utf16BE);
    CHECK(r.utf8 == kUtf8);
    CHECK_FALSE(r.lossy);

    SUBCASE("lone high surrogate") {
        r = decode_to_utf8("\x3D\xD8" "a\0"s, Encoding::Utf16LE);
        CHECK(r.utf8 == "\xEF\xBF\xBD" "a");
        CHECK(r.lossy);
    }
    SUBCASE("lone low surrogate") {
        r = decode_to_utf8("\x00\xDE"s, Encoding::Utf16LE);
        CHECK(r.utf8 == "\xEF\xBF\xBD");
        CHECK(r.lossy);
    }
    SUBCASE("odd trailing byte") {
        r = decode_to_utf8("a\0b"s, Encoding::Utf16LE);
        CHECK(r.utf8 == "a\xEF\xBF\xBD");
        CHECK(r.lossy);
    }
    SUBCASE("utf8 passthrough keeps invalid bytes") {
        r = decode_to_utf8("a\xFF", Encoding::Utf8);
        CHECK(r.utf8 == "a\xFF");
        CHECK_FALSE(r.lossy);
    }
}

TEST_CASE("encoding: UTF-8 encoder") {
    bool lossy = true;
    CHECK(encode_all(kUtf8, Encoding::Utf16LE, &lossy) == kUtf16LE);
    CHECK_FALSE(lossy);
    CHECK(encode_all(kUtf8, Encoding::Utf16BE) == swap_bytes(kUtf16LE));
    CHECK(encode_all("x\xFFy", Encoding::Utf8, &lossy) == "x\xFFy");  // UTF-8 — байты как есть
    CHECK_FALSE(lossy);

    CHECK(encode_all("x\xFFy", Encoding::Utf16LE, &lossy) == "x\0\xFD\xFFy\0"s);
    CHECK(lossy);
    CHECK(encode_all("\xE2\x82", Encoding::Utf16LE, &lossy) == "\xFD\xFF"s);  // обрыв в конце
    CHECK(lossy);
    CHECK(encode_all("\xEF\xBF\xBD", Encoding::Utf16LE, &lossy) == "\xFD\xFF"s);  // честный U+FFFD
    CHECK_FALSE(lossy);
}

TEST_CASE("encoding: streaming encoder is split-invariant") {
    const std::string inputs[] = {kUtf8, kUtf8 + "\xE2\x82" + "z", "\xF0\x9F" "a\xC3\xA9", kUtf8 + kUtf8};
    for (const std::string& in : inputs) {
        bool lossy_whole = false;
        const std::string whole = encode_all(in, Encoding::Utf16LE, &lossy_whole);
        for (std::size_t a = 0; a <= in.size(); ++a) {
            for (std::size_t b = a; b <= in.size(); ++b) {
                Utf8Encoder enc(Encoding::Utf16LE);
                std::string out;
                enc.feed(std::string_view(in).substr(0, a), out);
                enc.feed(std::string_view(in).substr(a, b - a), out);
                enc.feed(std::string_view(in).substr(b), out);
                enc.finish(out);
                REQUIRE(out == whole);
                REQUIRE(enc.lossy() == lossy_whole);
            }
        }
    }
}

TEST_CASE("encoding: roundtrip all code points through UTF-16") {
    std::string all;
    for (char32_t cp = 0; cp <= 0x10FFFF; cp += (cp < 0x800 ? 1 : 97))
        if (cp < 0xD800 || cp > 0xDFFF) utf8::append(all, cp);
    for (Encoding e : {Encoding::Utf16LE, Encoding::Utf16BE}) {
        bool lossy = true;
        const std::string encoded = encode_all(all, e, &lossy);
        CHECK_FALSE(lossy);
        const DecodeResult back = decode_to_utf8(encoded, e);
        CHECK_FALSE(back.lossy);
        CHECK(back.utf8 == all);
    }
}
