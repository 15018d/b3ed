// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include "core/text_position.hpp"

using namespace b3ed;

TEST_CASE("text_position: offset <-> (line, column)") {
    const PieceTree t("ab\ncde\n\nf");
    CHECK(position_of(t, 0) == TextPosition{0, 0});
    CHECK(position_of(t, 2) == TextPosition{0, 2});  // позиция '\n' — конец строки 0
    CHECK(position_of(t, 3) == TextPosition{1, 0});
    CHECK(position_of(t, 7) == TextPosition{2, 0});
    CHECK(position_of(t, 8) == TextPosition{3, 0});
    CHECK(position_of(t, 9) == TextPosition{3, 1});
    CHECK(position_of(t, 100) == TextPosition{3, 1});

    for (std::size_t off = 0; off <= t.size(); ++off) CHECK(offset_of(t, position_of(t, off)) == off);

    CHECK(offset_of(t, {0, 99}) == 2);   // колонка за концом строки
    CHECK(offset_of(t, {99, 0}) == 8);   // строка за концом текста → последняя
    CHECK(offset_of(t, {99, 99}) == 9);
}

TEST_CASE("text_position: utf16 columns") {
    // "aЯ😀b": a(1 байт,1 unit) Я(2,1) 😀(4,2) b(1,1)
    const PieceTree t("x\na\xD0\xAF\xF0\x9F\x98\x80" "b");
    CHECK(utf16_column(t, {1, 0}) == 0);
    CHECK(utf16_column(t, {1, 1}) == 1);
    CHECK(utf16_column(t, {1, 3}) == 2);
    CHECK(utf16_column(t, {1, 7}) == 4);
    CHECK(utf16_column(t, {1, 8}) == 5);
    CHECK(utf16_column(t, {1, 2}) == 1);   // внутри «Я» → начало символа
    CHECK(utf16_column(t, {1, 5}) == 2);   // внутри эмодзи
    CHECK(utf16_column(t, {1, 99}) == 5);

    CHECK(position_from_utf16(t, 1, 0) == TextPosition{1, 0});
    CHECK(position_from_utf16(t, 1, 2) == TextPosition{1, 3});
    CHECK(position_from_utf16(t, 1, 3) == TextPosition{1, 3});  // середина суррогатной пары
    CHECK(position_from_utf16(t, 1, 4) == TextPosition{1, 7});
    CHECK(position_from_utf16(t, 1, 5) == TextPosition{1, 8});
    CHECK(position_from_utf16(t, 1, 50) == TextPosition{1, 8});
    CHECK(position_from_utf16(t, 7, 0) == TextPosition{1, 0});

    for (std::size_t col : {0u, 1u, 3u, 7u, 8u})
        CHECK(position_from_utf16(t, 1, utf16_column(t, {1, col})).column == col);
}
