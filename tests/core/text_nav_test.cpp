// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include "core/text_nav.hpp"

using namespace b3ed;

TEST_CASE("text_nav: classify") {
    CHECK(classify(U'a') == CharClass::Word);
    CHECK(classify(U'_') == CharClass::Word);
    CHECK(classify(U'7') == CharClass::Word);
    CHECK(classify(U'ж') == CharClass::Word);
    CHECK(classify(U'漢') == CharClass::Word);
    CHECK(classify(U' ') == CharClass::Whitespace);
    CHECK(classify(U'\t') == CharClass::Whitespace);
    CHECK(classify(0x00A0) == CharClass::Whitespace);  // неразрывный пробел
    CHECK(classify(U'\n') == CharClass::Newline);
    CHECK(classify(U'.') == CharClass::Punctuation);
    CHECK(classify(U'«') == CharClass::Punctuation);
    CHECK(classify(U'—') == CharClass::Punctuation);
    CHECK(classify(U'é') == CharClass::Word);
}

TEST_CASE("text_nav: char boundaries over UTF-8 and invalid bytes") {
    const PieceTree t("aЯ\xF0\x9F\x98\x80\xFF" "b");  // a(1) Я(2) 😀(4) \xFF(1) b(1)
    CHECK(next_char(t, 0) == 1);
    CHECK(next_char(t, 1) == 3);
    CHECK(next_char(t, 3) == 7);
    CHECK(next_char(t, 7) == 8);  // невалидный байт — отдельный «символ»
    CHECK(next_char(t, 8) == 9);
    CHECK(next_char(t, 9) == 9);

    CHECK(prev_char(t, 9) == 8);
    CHECK(prev_char(t, 8) == 7);
    CHECK(prev_char(t, 7) == 3);
    CHECK(prev_char(t, 3) == 1);
    CHECK(prev_char(t, 1) == 0);
    CHECK(prev_char(t, 0) == 0);

    const PieceTree orphan("x\x80\x80y");  // одиночные байты продолжения
    CHECK(prev_char(orphan, 3) == 2);
    CHECK(next_char(orphan, 1) == 2);
}

TEST_CASE("text_nav: word movement") {
    //                0         1         2
    //                0123456789012345678901234
    const PieceTree t("  foo.bar(baz)  qux\n  end");
    CHECK(word_end_right(t, 0) == 5);    // пробелы + "foo"
    CHECK(word_end_right(t, 5) == 6);    // "."
    CHECK(word_end_right(t, 6) == 9);    // "bar"
    CHECK(word_end_right(t, 13) == 14);  // ")"
    CHECK(word_end_right(t, 14) == 19);  // "  qux"
    CHECK(word_end_right(t, 19) == 20);  // перевод строки — отдельная остановка
    CHECK(word_end_right(t, 20) == 25);
    CHECK(word_end_right(t, 25) == 25);

    CHECK(word_start_left(t, 25) == 22);
    CHECK(word_start_left(t, 22) == 20);  // пробелы до начала строки
    CHECK(word_start_left(t, 20) == 19);  // перевод строки
    CHECK(word_start_left(t, 19) == 16);
    CHECK(word_start_left(t, 16) == 13);  // "  " + ")"
    CHECK(word_start_left(t, 5) == 2);
    CHECK(word_start_left(t, 2) == 0);

    const PieceTree ru("привет, мир");
    CHECK(word_end_right(ru, 0) == 12);  // «привет» — 12 байт
    CHECK(word_start_left(ru, ru.size()) == 14);
}

TEST_CASE("text_nav: word_at") {
    const PieceTree t("one two_2, три");
    CHECK(word_at(t, 0) == TextRange{0, 3});
    CHECK(word_at(t, 3) == TextRange{0, 3});  // сразу после слова
    CHECK(word_at(t, 5) == TextRange{4, 9});
    CHECK(word_at(t, 9) == TextRange{4, 9});
    CHECK(word_at(t, 10) == TextRange{10, 10});  // между «,» и пробелом — нет слова
    CHECK(word_at(t, 13) == TextRange{11, 17});
    CHECK(word_at(t, 100) == TextRange{11, 17});
}

TEST_CASE("text_nav: lines and smart home") {
    const PieceTree t("first\n    indented\n\t\n");
    CHECK(line_start_at(t, 3) == 0);
    CHECK(line_end_at(t, 3) == 5);
    CHECK(line_start_at(t, 12) == 6);
    CHECK(line_end_at(t, 12) == 18);

    CHECK(smart_home(t, 15) == 10);  // к отступу
    CHECK(smart_home(t, 10) == 6);   // уже на отступе → к началу строки
    CHECK(smart_home(t, 6) == 10);   // и обратно
    CHECK(smart_home(t, 20) == 19);  // строка из одних пробелов: отступ = конец строки → начало
    CHECK(smart_home(t, 19) == 20);
    CHECK(smart_home(t, t.size()) == t.size());
}
