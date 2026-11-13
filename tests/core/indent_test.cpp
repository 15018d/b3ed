// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include "core/indent.hpp"

using namespace b3ed;

TEST_CASE("indent: previous stops use visual columns for spaces and mixed tabs") {
    const PieceTree text("x\n  \t      y\n");
    CHECK(previous_indent_stop(text, 2, 4) == 2);  // начало строки
    CHECK(previous_indent_stop(text, 3, 4) == 2);
    CHECK(previous_indent_stop(text, 5, 4) == 2);  // два пробела + таб: колонка 4
    CHECK(previous_indent_stop(text, 6, 4) == 5);
    CHECK(previous_indent_stop(text, 9, 4) == 5);  // колонка 8
    CHECK(previous_indent_stop(text, 11, 4) == 9);  // колонка 10
    CHECK(previous_indent_stop(text, 12, 4) == 12);  // после текста — не отступ
    CHECK(previous_indent_stop(text, text.size(), 4) == text.size());
}

TEST_CASE("indent: widths include one and non-power-of-two values") {
    const PieceTree text("       x");
    CHECK(previous_indent_stop(text, 7, 3) == 6);
    CHECK(previous_indent_stop(text, 6, 3) == 3);
    CHECK(previous_indent_stop(text, 7, 1) == 6);
    CHECK(previous_indent_stop(text, 7, 0) == 6);
    CHECK(previous_indent_stop(text, 7, -1) == 6);
    CHECK(previous_indent_stop(text, 7, 16) == 0);
    CHECK(previous_indent_stop(PieceTree{}, 0, 4) == 0);
}

TEST_CASE("indent: stops cross piece boundaries without consuming non-whitespace") {
    PieceTree text("  x");
    text.insert(2, "  \t ");
    CHECK(text.text() == "    \t x");
    CHECK(previous_indent_stop(text, 6, 4) == 5);
    CHECK(previous_indent_stop(text, 5, 4) == 4);
    CHECK(previous_indent_stop(text, 7, 4) == 7);
    const PieceTree unicode("  α  ");
    CHECK(previous_indent_stop(unicode, unicode.size(), 4) == unicode.size());
}
