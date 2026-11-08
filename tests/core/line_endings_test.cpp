// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <string>

#include "core/line_endings.hpp"

using namespace b3ed;

TEST_CASE("line_endings: count and dominant") {
    auto s = count_line_endings("a\nb\r\nc\rd\r\n");
    CHECK(s.lf == 1);
    CHECK(s.crlf == 2);
    CHECK(s.cr == 1);
    CHECK(s.mixed());
    CHECK(s.dominant(LineEnding::LF) == LineEnding::CRLF);

    s = count_line_endings("no newlines");
    CHECK(s.total() == 0);
    CHECK_FALSE(s.mixed());
    CHECK(s.dominant(LineEnding::CRLF) == LineEnding::CRLF);

    CHECK(count_line_endings("a\nb\r\n").dominant(LineEnding::CR) == LineEnding::LF);  // ничья → LF
    CHECK(count_line_endings("\r").cr == 1);
    CHECK(count_line_endings("\r\r\n").cr == 1);
}

TEST_CASE("line_endings: normalize in place") {
    std::string t = "a\r\nb\rc\nd\r\r\n";
    const auto s = normalize_to_lf(t);
    CHECK(t == "a\nb\nc\nd\n\n");
    CHECK(s.crlf == 2);
    CHECK(s.cr == 2);
    CHECK(s.lf == 1);

    std::string lf = "x\ny";
    normalize_to_lf(lf);
    CHECK(lf == "x\ny");
}

TEST_CASE("line_endings: convert back") {
    std::string out;
    append_converted(out, "a\nb\n\nc", LineEnding::CRLF);
    CHECK(out == "a\r\nb\r\n\r\nc");
    out.clear();
    append_converted(out, "a\nb", LineEnding::CR);
    CHECK(out == "a\rb");
    out.clear();
    append_converted(out, "a\nb", LineEnding::LF);
    CHECK(out == "a\nb");

    // normalize → convert восстанавливает однородный исходник
    for (LineEnding e : {LineEnding::LF, LineEnding::CRLF, LineEnding::CR}) {
        std::string src;
        append_converted(src, "one\ntwo\n\nthree\n", e);
        std::string norm = src;
        CHECK(normalize_to_lf(norm).dominant(LineEnding::LF) == e);
        std::string back;
        append_converted(back, norm, e);
        CHECK(back == src);
    }
}
