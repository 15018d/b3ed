// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>

#include <cerrno>

#include "core/document.hpp"
#include "core/utf8.hpp"

using namespace b3ed;

TEST_CASE("loading: UTF-16 decoding can stop inside a large payload") {
    std::string bytes(2 * 1024 * 1024, '\0');
    for (std::size_t i = 0; i < bytes.size(); i += 2) bytes[i] = 'x';
    int probes = 0;
    const auto result = decode_to_utf8(bytes, Encoding::Utf16LE, [&] { return ++probes == 3; });
    REQUIRE_FALSE(result);
    CHECK(result.error().code == ECANCELED);
    CHECK(probes == 3);
    const auto complete = decode_to_utf8(bytes, Encoding::Utf16LE, [] { return false; });
    REQUIRE(complete);
    CHECK(complete->utf8 == std::string(bytes.size() / 2, 'x'));
}

TEST_CASE("loading: UTF-8 validation, line ending conversion and indexing are cancellable") {
    const std::string text(2 * 1024 * 1024, 'x');
    SUBCASE("validation") {
        int probes = 0;
        const auto result = utf8::is_valid(text, [&] { return ++probes == 2; });
        REQUIRE_FALSE(result);
        CHECK(result.error().code == ECANCELED);
    }
    SUBCASE("line scan") {
        int probes = 0;
        const auto result = count_line_endings(text, [&] { return ++probes == 2; });
        REQUIRE_FALSE(result);
        CHECK(result.error().code == ECANCELED);
    }
    SUBCASE("normalization") {
        std::string lines;
        for (int i = 0; i < 100000; ++i) lines += "a\r\n";
        int scan_probes = 0;
        REQUIRE(count_line_endings(lines, [&] {
            ++scan_probes;
            return false;
        }));
        int probes = 0;
        const auto result = normalize_to_lf(lines, [&] { return ++probes == scan_probes + 2; });
        REQUIRE_FALSE(result);
        CHECK(result.error().code == ECANCELED);
    }
    SUBCASE("index") {
        std::string bytes = text;
        int probes = 0;
        const auto result = PieceTree::adopt(std::move(bytes), [&] { return ++probes == 3; });
        REQUIRE_FALSE(result);
        CHECK(result.error().code == ECANCELED);
    }
}

TEST_CASE("loading: a cancelled document never publishes partial LoadInfo") {
    std::string bytes(2 * 1024 * 1024, 'x');
    SUBCASE("UTF-16") {
        bytes.insert(0, "\xff\xfe");
    }
    SUBCASE("binary") {
        bytes[0] = '\0';
    }
    LoadInfo info;
    info.encoding = Encoding::Utf16BE;
    int probes = 0;
    const auto result = Document::from_bytes(std::move(bytes), &info, LineEnding::LF,
                                             [&] { return ++probes == 5; });
    REQUIRE_FALSE(result);
    CHECK(result.error().code == ECANCELED);
    CHECK(info.encoding == Encoding::Utf16BE);
}

TEST_CASE("loading: cancellation-aware factory preserves decoding and binary semantics") {
    std::string bytes, expected;
    bool binary = false, lossy = false, invalid = false, bom = false;
    Encoding encoding = Encoding::Utf8;
    LineEnding ending = LineEnding::CRLF;
    SUBCASE("invalid UTF-8") {
        bytes = "x\xff\r\ny";
        expected = "x\xff\ny";
        invalid = true;
    }
    SUBCASE("binary CRLF") {
        bytes = std::string("\0x\r\ny", 6);
        expected = bytes;
        binary = true;
        ending = LineEnding::LF;
    }
    SUBCASE("odd UTF-16") {
        bytes = std::string(
            "\xff\xfe"
            "a\0x",
            5);
        expected = "a\xef\xbf\xbd";
        lossy = bom = true;
        encoding = Encoding::Utf16LE;
        ending = LineEnding::LF;
    }
    SUBCASE("UTF-8 BOM") {
        bytes =
            "\xef\xbb\xbf"
            "a\r\nb\r";
        expected = "a\nb\n";
        bom = true;
    }
    LoadInfo info;
    const auto document =
        Document::from_bytes(std::move(bytes), &info, LineEnding::LF, [] { return false; });
    REQUIRE(document);
    CHECK(document->text().text() == expected);
    CHECK(document->encoding() == encoding);
    CHECK(document->line_ending() == ending);
    CHECK(document->has_bom() == bom);
    CHECK(info.binary == binary);
    CHECK(info.lossy == lossy);
    CHECK(info.invalid_utf8 == invalid);
}
