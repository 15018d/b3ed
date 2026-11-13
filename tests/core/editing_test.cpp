// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <string>
#include <string_view>
#include <vector>

#include "core/editing.hpp"

using namespace b3ed;
using namespace b3ed::editing;

namespace {

SelectionSet carets(std::initializer_list<std::size_t> positions) {
    std::vector<Selection> v;
    for (std::size_t p : positions) v.push_back(Selection::caret(p));
    return SelectionSet(std::move(v));
}

std::vector<std::size_t> heads(const SelectionSet& s) {
    std::vector<std::size_t> out;
    for (const Selection& sel : s) out.push_back(sel.head);
    return out;
}

void type(Document& doc, SelectionSet& sels, std::string_view text) {
    for (std::size_t i = 0; i < text.size(); ++i) REQUIRE(insert_text(doc, sels, text.substr(i, 1)));
}

}  // namespace

TEST_CASE("editing: multi-cursor typing") {
    Document doc("a\nb\nc", LineEnding::LF);
    SelectionSet sels = carets({1, 3, 5});
    REQUIRE(insert_text(doc, sels, "X"));
    CHECK(doc.text().text() == "aX\nbX\ncX");
    CHECK(heads(sels) == std::vector<std::size_t>{2, 5, 8});

    REQUIRE(insert_text(doc, sels, "yz"));
    CHECK(doc.text().text() == "aXyz\nbXyz\ncXyz");
    CHECK(heads(sels) == std::vector<std::size_t>{4, 9, 14});
}

TEST_CASE("editing: typing replaces selections") {
    Document doc("one two three", LineEnding::LF);
    SelectionSet sels({Selection::range(0, 3), Selection::range(8, 13)});
    REQUIRE(insert_text(doc, sels, "1"));
    CHECK(doc.text().text() == "1 two 1");
    CHECK(heads(sels) == std::vector<std::size_t>{1, 7});
}

TEST_CASE("editing: backspace and delete") {
    SUBCASE("removes whole UTF-8 characters") {
        Document doc("aЯ😀", LineEnding::LF);
        SelectionSet sels = carets({doc.text().size()});
        REQUIRE(delete_backward(doc, sels));
        CHECK(doc.text().text() == "aЯ");
        REQUIRE(delete_backward(doc, sels));
        CHECK(doc.text().text() == "a");
        CHECK(heads(sels) == std::vector<std::size_t>{1});
    }
    SUBCASE("at the edges nothing happens") {
        Document doc("ab", LineEnding::LF);
        SelectionSet sels = carets({0});
        REQUIRE(delete_backward(doc, sels));
        SelectionSet end = carets({2});
        REQUIRE(delete_forward(doc, end));
        CHECK(doc.text().text() == "ab");
        CHECK_FALSE(doc.can_undo());
    }
    SUBCASE("adjacent carets merge after deleting") {
        Document doc("abcd", LineEnding::LF);
        SelectionSet sels = carets({2, 3, 4});
        REQUIRE(delete_backward(doc, sels));
        CHECK(doc.text().text() == "a");
        CHECK(sels.size() == 1);
        CHECK(heads(sels) == std::vector<std::size_t>{1});
    }
    SUBCASE("caret at doc start with others still deletes") {
        Document doc("ab\ncd", LineEnding::LF);
        SelectionSet sels = carets({0, 3});
        REQUIRE(delete_backward(doc, sels));
        CHECK(doc.text().text() == "abcd");
        CHECK(heads(sels) == std::vector<std::size_t>{0, 2});
    }
    SUBCASE("delete forward and selections") {
        Document doc("hello world", LineEnding::LF);
        SelectionSet sels({Selection::caret(0), Selection::range(11, 6)});
        REQUIRE(delete_forward(doc, sels));
        CHECK(doc.text().text() == "ello ");
        CHECK(heads(sels) == std::vector<std::size_t>{0, 5});
    }
    SUBCASE("word deletion") {
        Document doc("foo.bar baz", LineEnding::LF);
        SelectionSet sels = carets({doc.text().size()});
        REQUIRE(delete_word_backward(doc, sels));
        CHECK(doc.text().text() == "foo.bar ");
        REQUIRE(delete_word_backward(doc, sels));
        CHECK(doc.text().text() == "foo.");
        SelectionSet front = carets({0});
        REQUIRE(delete_word_forward(doc, front));
        CHECK(doc.text().text() == ".");
    }
}

TEST_CASE("editing: movement") {
    const PieceTree t("foo bar\n  baz");
    SUBCASE("char left/right collapse selections to their edge") {
        const SelectionSet s(Selection::range(1, 6));
        CHECK(move(t, s, Motion::CharLeft, false).primary() == Selection::caret(1));
        CHECK(move(t, s, Motion::CharRight, false).primary() == Selection::caret(6));
        CHECK(move(t, s, Motion::CharRight, true).primary() == Selection::range(1, 7));
    }
    SUBCASE("word and line motions, extend keeps anchor") {
        SelectionSet s = carets({0});
        s = move(t, s, Motion::WordRight, false);
        CHECK(s.primary() == Selection::caret(3));
        s = move(t, s, Motion::LineEnd, true);
        CHECK(s.primary() == Selection::range(3, 7));
        s = move(t, s, Motion::DocumentEnd, false);
        CHECK(s.primary() == Selection::caret(t.size()));
        s = move(t, s, Motion::SmartHome, false);
        CHECK(s.primary() == Selection::caret(10));
        s = move(t, s, Motion::SmartHome, false);
        CHECK(s.primary() == Selection::caret(8));
    }
    SUBCASE("carets merge when they meet") {
        const SelectionSet s = carets({1, 5, 9});
        const SelectionSet moved = move(t, s, Motion::DocumentStart, false);
        CHECK(moved.size() == 1);
        CHECK(moved.primary() == Selection::caret(0));
    }
}

TEST_CASE("editing: selection commands") {
    const PieceTree t("alpha\nbeta\ngamma\n");
    CHECK(select_all(t).primary() == Selection::range(0, t.size()));

    SUBCASE("expand to lines grows by a line on repeat") {
        SelectionSet s = carets({7});
        s = expand_to_lines(t, s);
        CHECK(s.primary() == Selection::range(6, 11));
        s = expand_to_lines(t, s);
        CHECK(s.primary() == Selection::range(6, 17));
        s = expand_to_lines(t, s);
        CHECK(s.primary() == Selection::range(6, t.size()));
    }
    SUBCASE("split into lines") {
        const SelectionSet s = split_into_lines(t, SelectionSet(Selection::range(2, 13)));
        REQUIRE(s.size() == 3);
        CHECK(s[0] == Selection::range(2, 5));
        CHECK(s[1] == Selection::range(6, 10));
        CHECK(s[2] == Selection::range(11, 13));
    }
    SUBCASE("expand to words") {
        const SelectionSet s = expand_to_words(t, carets({1, 8}));
        CHECK(s[0] == Selection::range(0, 5));
        CHECK(s[1] == Selection::range(6, 10));
    }
}

TEST_CASE("editing: add next occurrence (Ctrl+D)") {
    const PieceTree t("x foo y foo z foo");
    SelectionSet s = carets({9});  // внутри второго "foo"
    s = add_next_occurrence(t, s);
    CHECK(s.primary() == Selection::range(8, 11));
    s = add_next_occurrence(t, s);
    CHECK(s.size() == 2);
    CHECK(s.primary() == Selection::range(14, 17));
    s = add_next_occurrence(t, s);  // переход через конец документа
    CHECK(s.size() == 3);
    CHECK(s.primary() == Selection::range(2, 5));
    const SelectionSet same = add_next_occurrence(t, s);  // всё уже выделено
    CHECK(same == s);

    SUBCASE("then typing replaces all occurrences") {
        Document doc("x foo y foo z foo", LineEnding::LF);
        REQUIRE(insert_text(doc, s, "bar", kNoUndoGroup));
        CHECK(doc.text().text() == "x bar y bar z bar");
    }
}

TEST_CASE("editing: per-cursor paste") {
    Document doc("a\nb", LineEnding::LF);
    SelectionSet sels = carets({1, 3});
    const std::string_view texts[] = {"1", "22"};
    REQUIRE(insert_texts(doc, sels, texts));
    CHECK(doc.text().text() == "a1\nb22");
    const std::string_view wrong[] = {"only one"};
    CHECK_FALSE(insert_texts(doc, sels, wrong));
}

TEST_CASE("editing: undo restores selections") {
    Document doc("", LineEnding::LF);
    SelectionSet sels;
    type(doc, sels, "abc");
    CHECK(doc.history().undo_size() == 1);  // набор склеился

    sels = SelectionSet(Selection::caret(1));  // курсор переставили — новый шаг undo
    type(doc, sels, "X");
    CHECK(doc.text().text() == "aXbc");
    CHECK(doc.history().undo_size() == 2);

    REQUIRE(undo(doc, sels));
    CHECK(doc.text().text() == "abc");
    CHECK(sels.primary() == Selection::caret(1));  // куда курсор поставили перед вводом
    REQUIRE(undo(doc, sels));
    CHECK(doc.text().empty());
    CHECK(sels.primary() == Selection::caret(0));
    CHECK_FALSE(undo(doc, sels));

    REQUIRE(redo(doc, sels));
    CHECK(sels.primary() == Selection::caret(3));
    REQUIRE(redo(doc, sels));
    CHECK(sels.primary() == Selection::caret(2));
    CHECK_FALSE(redo(doc, sels));
}

TEST_CASE("editing: typing is undone word by word") {
    Document doc("", LineEnding::LF);
    SelectionSet sels;
    type(doc, sels, "hello world");
    REQUIRE(undo(doc, sels));
    CHECK(doc.text().text() == "hello ");
    REQUIRE(undo(doc, sels));
    CHECK(doc.text().empty());
}

TEST_CASE("editing: undo of edits without stored selections maps carets") {
    Document doc("abc", LineEnding::LF);
    REQUIRE(doc.insert(0, ">>"));  // правка «снаружи» (плагин, другой вид)
    SelectionSet sels = carets({5});
    REQUIRE(undo(doc, sels));
    CHECK(doc.text().text() == "abc");
    CHECK(sels.primary() == Selection::caret(3));
}

TEST_CASE("editing graphemes: movement and directional selection keep composed characters atomic") {
    const PieceTree text("Aé👩🏽‍💻🇷🇺Z");
    const std::vector<std::size_t> stops{0, 1, 4, 19, 27, 28};
    SelectionSet selections;
    for (std::size_t i = 1; i < stops.size(); ++i) {
        selections = move(text, selections, Motion::CharRight, false); CHECK(selections.primary().head == stops[i]);
    }
    for (std::size_t i = stops.size() - 1; i > 0; --i) {
        selections = move(text, selections, Motion::CharLeft, true);
        CHECK(selections.primary().head == stops[i - 1]); CHECK(selections.primary().anchor == 28);
    }
    selections = SelectionSet(Selection::range(2, 3));
    CHECK(move(text, selections, Motion::CharLeft, false).primary().head == 1);
    CHECK(move(text, selections, Motion::CharRight, false).primary().head == 4);
}
TEST_CASE("editing graphemes: Backspace and Delete remove whole clusters with undo and redo") {
    for (const auto& cluster : {std::string("é"), std::string("👩🏽‍💻"), std::string("🇷🇺"), std::string("각"), std::string("क्ष")}) {
        for (const bool backward : {false, true}) {
            Document doc("A" + cluster + "Z"); SelectionSet selections(Selection::caret(backward ? cluster.size() + 1 : 1));
            const auto original = selections;
            const auto deleted = backward ? delete_backward(doc, selections) : delete_forward(doc, selections); REQUIRE(deleted);
            CHECK(doc.text().text() == "AZ"); CHECK(selections.primary().head == 1);
            REQUIRE(undo(doc, selections)); CHECK(doc.text().text() == "A" + cluster + "Z"); CHECK(selections == original);
            REQUIRE(redo(doc, selections)); CHECK(doc.text().text() == "AZ");
        }
    }
}
TEST_CASE("editing graphemes: partial byte selections and carets delete the containing cluster") {
    for (const auto selection : {Selection::caret(2), Selection::caret(3), Selection::range(2, 3), Selection::range(3, 2)}) {
        for (const bool backward : {false, true}) {
            Document doc("AéZ"); SelectionSet selections(selection);
            const auto deleted = backward ? delete_backward(doc, selections) : delete_forward(doc, selections); REQUIRE(deleted);
            CHECK(doc.text().text() == "AZ"); REQUIRE(undo(doc, selections)); CHECK(selections.primary() == selection);
        }
    }
    Document exact("AéZ"); REQUIRE(exact.erase(2, 2)); CHECK(exact.text().text() == "AeZ");
}
TEST_CASE("editing graphemes: overlapping deletions preserve the primary cursor in a later merged group") {
    Document doc("xyz á b"); SelectionSet selections({Selection::caret(1), Selection::caret(5), Selection::caret(7)}, 2);
    REQUIRE(delete_backward(doc, selections)); CHECK(doc.text().text() == "yz  b");
    REQUIRE(selections.size() == 2); CHECK(selections.primary_index() == 1); CHECK(selections.primary().head == 3);
    REQUIRE(undo(doc, selections)); CHECK(selections.primary_index() == 2);
}
TEST_CASE("editing graphemes: word movement and deletion never stop between punctuation and a mark") {
    const PieceTree text(".́abc");
    CHECK(word_end_right(text, 0) == 3); CHECK(word_start_left(text, text.size()) == 0);
    Document doc(".́abc"); SelectionSet selections(Selection::caret(0));
    REQUIRE(delete_word_forward(doc, selections)); CHECK(doc.text().text() == "abc");
}

TEST_CASE("editing: smart Backspace combines indentation, graphemes and selections atomically") {
    Document doc("      x\n\t  y\né\nend");
    SelectionSet sels({Selection::caret(6), Selection::caret(11),
                       Selection::caret(16), Selection::range(20, 18)}, 2);
    const auto before = sels;
    REQUIRE(delete_backward(doc, sels, 4));
    CHECK(doc.text().text() == "    x\n\ty\n\ne");
    CHECK(heads(sels) == std::vector<std::size_t>{4, 7, 9, 11});
    CHECK(sels.primary_index() == 2);
    REQUIRE(undo(doc, sels));
    CHECK(doc.text().text() == "      x\n\t  y\né\nend");
    CHECK(sels == before);
    REQUIRE(redo(doc, sels));
    CHECK(doc.text().text() == "    x\n\ty\n\ne");
}

TEST_CASE("editing: overlapping indentation deletions preserve the primary cursor") {
    Document doc("        x");
    SelectionSet sels({Selection::caret(5), Selection::caret(7), Selection::caret(8)}, 1);
    const auto before = sels;
    REQUIRE(delete_backward(doc, sels, 4));
    CHECK(doc.text().text() == "    x");
    REQUIRE(sels.size() == 1);
    CHECK(sels.primary().head == 4);
    REQUIRE(undo(doc, sels));
    CHECK(sels == before);
}

TEST_CASE("editing: smart Backspace preserves whitespace graphemes and deletes newlines normally") {
    for (const auto pos : {std::size_t{4}, std::size_t{6}}) {
        Document doc("    ́x");
        SelectionSet sels(Selection::caret(pos));
        REQUIRE(delete_backward(doc, sels, 4));
        CHECK(doc.text().text() == "   x");
    }
    Document doc("a\n    b");
    SelectionSet sels(Selection::caret(2));
    REQUIRE(delete_backward(doc, sels, 4));
    CHECK(doc.text().text() == "a    b");
    REQUIRE(delete_backward(doc, sels, 4));
    CHECK(doc.text().text() == "    b");
    REQUIRE(delete_backward(doc, sels, 4));
    CHECK(doc.text().text() == "    b");
}
