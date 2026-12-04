// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

#include "ui/editor_controller.hpp"
#include "core/grapheme.hpp"

using namespace b3ed;
using namespace b3ed::ui;
using C = EditorCommand;

namespace {

// Редактор на сетке: ячейка 10 px, строка 20 px, вид 400x200 (10 строк).
struct Fixture {
    std::shared_ptr<Document> doc;
    CellMeasurer measurer{10, 20};
    MemoryClipboard clipboard;
    std::unique_ptr<EditorController> ed;

    explicit Fixture(std::string_view text, EditorOptions opts = {}) {
        doc = std::make_shared<Document>(text, LineEnding::LF);
        ed = std::make_unique<EditorController>(doc, measurer, clipboard, opts);
        ed->set_viewport(400, 200);
    }
    std::string text() const { return doc->text().text(); }
    void caret(std::size_t pos) { ed->set_selections(SelectionSet(Selection::caret(pos))); }
    void carets(std::initializer_list<std::size_t> ps) {
        std::vector<Selection> v;
        for (auto p : ps) v.push_back(Selection::caret(p));
        ed->set_selections(SelectionSet(std::move(v)));
    }
    std::vector<std::size_t> heads() const {
        std::vector<std::size_t> out;
        for (const auto& s : ed->selections()) out.push_back(s.head);
        return out;
    }
    std::size_t head() const { return ed->selections().primary().head; }
};

}  // namespace

TEST_CASE("editor decorations: shared layers preserve search, diagnostics, selections and undo") {
    Fixture f("abc");
    f.ed->set_highlights({{0, 1}}); f.ed->set_underlines({{{1, 2}, 0, 7}});
    f.caret(2); const auto revision = f.ed->revision();
    const auto layer = std::make_shared<const std::vector<TextDecoration>>(std::vector<TextDecoration>{{{0, 2}}});
    f.ed->set_decorations(layer); CHECK(f.ed->revision() > revision);
    REQUIRE(f.ed->decorations().size() == 1); CHECK(f.ed->decorations().data() == layer->data());
    CHECK(f.ed->highlights() == std::vector<TextRange>{{0, 1}}); CHECK(f.ed->underlines().size() == 1);
    CHECK(f.head() == 2); CHECK_FALSE(f.doc->is_modified()); CHECK_FALSE(f.doc->can_undo());
    f.ed->set_decorations(nullptr); CHECK(f.ed->decorations().empty()); CHECK(f.ed->underlines().size() == 1);
}

TEST_CASE("editor decorations: all split controllers discard stale layers on edit and undo") {
    Fixture f("abc"); EditorController other(f.doc, f.measurer, f.clipboard);
    const auto layer = std::make_shared<const std::vector<TextDecoration>>(std::vector<TextDecoration>{{{0, 2}}});
    f.ed->set_decorations(layer); other.set_decorations(layer);
    REQUIRE(f.doc->insert(0, "x")); CHECK(f.ed->decorations().empty()); CHECK(other.decorations().empty());
    f.ed->set_decorations(layer); other.set_decorations(layer);
    REQUIRE(f.doc->undo()); CHECK(f.ed->decorations().empty()); CHECK(other.decorations().empty());
}

TEST_CASE("controller: typing and newline with auto-indent") {
    Fixture f("    foo\nbar");
    f.caret(7);
    f.ed->type("(");
    CHECK(f.text() == "    foo(\nbar");
    CHECK(f.ed->execute(C::Newline));
    CHECK(f.text() == "    foo(\n    \nbar");
    CHECK(f.head() == 13);

    SUBCASE("enter inside the indentation does not double it") {
        f.caret(2);
        f.ed->execute(C::Newline);
        // Слева от курсора 2 пробела — они и повторяются; 2 справа уезжают на новую строку.
        CHECK(f.text().starts_with("  \n    foo("));
    }
    SUBCASE("auto-indent can be disabled") {
        f.ed->set_options({.auto_indent = false});
        f.ed->execute(C::Newline);
        CHECK(f.text() == "    foo(\n    \n\nbar");
    }
}

TEST_CASE("controller: vertical movement keeps the goal column") {
    Fixture f("long line here\nab\nanother long line");
    f.caret(10);  // колонка 10 первой строки
    f.ed->execute(C::CursorDown);
    CHECK(f.head() == 17);  // короткая строка: в её конец (15 + 2)
    f.ed->execute(C::CursorDown);
    CHECK(f.head() == 18 + 10);  // колонка 10 восстановилась
    f.ed->execute(C::CursorUp);
    f.ed->execute(C::CursorUp);
    CHECK(f.head() == 10);
    f.ed->execute(C::CursorUp);  // выше первой строки — в начало документа
    CHECK(f.head() == 0);

    f.caret(20);
    f.ed->execute(C::SelectDown);
    const Selection s = f.ed->selections().primary();
    CHECK(s.anchor == 20);
    CHECK(s.head == f.doc->text().size());  // ниже последней — в конец, с выделением
    f.ed->execute(C::CursorLeft);  // горизонтальное движение сбрасывает goal
    CHECK(f.ed->selections().primary().goal == Selection::kNoGoal);
}

TEST_CASE("controller: page down moves by a screen and scrolls") {
    std::string text;
    for (int i = 0; i < 100; ++i) text += "line " + std::to_string(i) + "\n";
    Fixture f(text);
    f.caret(0);
    f.ed->execute(C::CursorPageDown);  // 10 видимых строк → шаг 9
    CHECK(f.doc->text().line_of_offset(f.head()) == 9);
    CHECK(f.ed->scroll_y() == doctest::Approx(180));
    f.ed->execute(C::CursorDocumentEnd);
    const auto [first, last] = f.ed->visible_lines();
    CHECK(last == 100);  // курсор в конце виден
    CHECK(first > 80);
}

TEST_CASE("controller: tab and shift+tab") {
    SUBCASE("caret: spaces up to the next indent stop") {
        Fixture f("a\nb");
        f.caret(1);
        f.ed->execute(C::Indent);
        CHECK(f.text() == "a   \nb");  // колонка 1 → до колонки 4
    }
    SUBCASE("tabs style") {
        Fixture f("a", {.indent = {.use_tabs = true, .width = 4}});
        f.caret(0);
        f.ed->execute(C::Indent);
        CHECK(f.text() == "\ta");
    }
    SUBCASE("multi-line selection indents lines, skipping empty ones") {
        Fixture f("one\n\ntwo\nthree");
        f.ed->set_selections(SelectionSet(Selection::range(1, 7)));
        f.ed->execute(C::Indent);
        CHECK(f.text() == "    one\n\n    two\nthree");
        f.ed->execute(C::Outdent);
        CHECK(f.text() == "one\n\ntwo\nthree");
        f.ed->execute(C::Outdent);  // отступать нечего — ничего не меняется
        CHECK(f.text() == "one\n\ntwo\nthree");
    }
    SUBCASE("outdent removes to the previous visual indentation stop") {
        Fixture f("\t\tx\n      y");
        f.ed->set_selections(SelectionSet(Selection::range(0, f.doc->text().size())));
        f.ed->execute(C::Outdent);
        CHECK(f.text() == "\tx\n    y");
    }
}

TEST_CASE("controller: outdent preserves mixed whitespace, selection direction and undo") {
    Fixture f("\t  α\n      β\n\nlast");
    const SelectionSet before({Selection::range(15, 0)}, 0);
    f.ed->set_selections(before);
    REQUIRE(f.ed->execute(C::Outdent));
    CHECK(f.text() == "\tα\n    β\n\nlast");
    CHECK(f.ed->selections().primary().head == 0);
    CHECK(f.ed->selections().primary().anchor == 11);
    REQUIRE(f.ed->execute(C::Undo));
    CHECK(f.text() == "\t  α\n      β\n\nlast");
    CHECK(f.ed->selections() == before);
    REQUIRE(f.ed->execute(C::Redo));
    CHECK(f.text() == "\tα\n    β\n\nlast");
}

TEST_CASE("controller: indentation commands preserve whitespace graphemes") {
    Fixture f("    ́x");
    f.caret(f.doc->text().size());
    REQUIRE(f.ed->execute(C::Outdent));
    CHECK(f.text() == " ́x");  // последний пробел со знаком — часть текста
    REQUIRE(f.ed->execute(C::Outdent));
    CHECK(f.text() == " ́x");
}

TEST_CASE("controller: smart Backspace follows view options, tabs and irregular stops") {
    Fixture f("\t      x", {.indent = {.use_tabs = true, .width = 4}});
    f.caret(7);  // визуальная колонка 10
    REQUIRE(f.ed->execute(C::DeleteBackward));
    CHECK(f.text() == "\t    x");
    CHECK(f.head() == 5);
    REQUIRE(f.ed->execute(C::DeleteBackward));
    CHECK(f.text() == "\tx");
    CHECK(f.head() == 1);
    REQUIRE(f.ed->execute(C::Undo));
    CHECK(f.text() == "\t      x");
    CHECK(f.head() == 7);
    auto options = f.ed->options();
    options.smart_backspace = false;
    f.ed->set_options(options);
    REQUIRE(f.ed->execute(C::DeleteBackward));
    CHECK(f.text() == "\t     x");
    options.smart_backspace = true;
    options.indent.width = 2;
    f.ed->set_options(options);
    REQUIRE(f.ed->execute(C::DeleteBackward));
    CHECK(f.text() == "\t    x");
}

TEST_CASE("controller: each Tab has its own undo step between typed words") {
    Fixture f("a");
    f.caret(1);
    f.ed->type("b");
    REQUIRE(f.ed->execute(C::Indent));
    f.ed->type("c");
    CHECK(f.text() == "ab  c");
    REQUIRE(f.ed->execute(C::Undo));
    CHECK(f.text() == "ab  ");
    REQUIRE(f.ed->execute(C::Undo));
    CHECK(f.text() == "ab");
    REQUIRE(f.ed->execute(C::Undo));
    CHECK(f.text() == "a");
}

TEST_CASE("controller: multiline indentation touches shared lines once and excludes the end line") {
    Fixture f("one\ntwo\nlast");
    const SelectionSet before({Selection::range(0, 1), Selection::range(2, 8)}, 1);
    f.ed->set_selections(before);
    REQUIRE(f.ed->execute(C::Indent));
    CHECK(f.text() == "    one\n    two\nlast");
    CHECK(f.ed->selections().primary_index() == 1);
    REQUIRE(f.ed->execute(C::Undo));
    CHECK(f.text() == "one\ntwo\nlast");
    CHECK(f.ed->selections() == before);
}

#if B3ED_WITH_TOOLS
TEST_CASE("controller brackets: generated closers skip without editing, including after redo") {
    for (const auto pair : {"()", "[]", "{}"}) {
        Fixture f("", {.auto_match_enabled = true});
        f.ed->type(std::string_view(pair, 1));
        CHECK(f.text() == pair); CHECK(f.head() == 1);
        const auto version = f.doc->version();
        f.ed->type(std::string_view(pair + 1, 1));
        CHECK(f.text() == pair); CHECK(f.head() == 2); CHECK(f.doc->version() == version);
        REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text().empty()); CHECK(f.head() == 0);
        REQUIRE(f.ed->execute(C::Redo)); CHECK(f.text() == pair); CHECK(f.head() == 1);
        f.ed->type(std::string_view(pair + 1, 1)); CHECK(f.text() == pair); CHECK(f.head() == 2);
    }
}

TEST_CASE("controller brackets: literal closers, words, quotes and bulk input stay literal") {
    Fixture f(")word", {.auto_match_enabled = true});
    f.ed->type(")"); CHECK(f.text() == "))word");
    f.caret(2); f.ed->type("("); CHECK(f.text() == "))(word");
    f.ed->type("[]{}"); CHECK(f.text() == "))([]{}word");
    f.ed->type("\""); CHECK(f.text() == "))([]{}\"word");
}

TEST_CASE("controller brackets: wrapping preserves Unicode, reversed selections and primary") {
    Fixture f("ά\nZ", {.auto_match_enabled = true});
    const SelectionSet before({Selection::range(4, 0), Selection::caret(6)}, 1);
    f.ed->set_selections(before);
    f.ed->type("[");
    CHECK(f.text() == "[ά]\nZ[]");
    CHECK(f.ed->selections()[0] == Selection::range(5, 1));
    CHECK(f.ed->selections().primary() == Selection::caret(9));
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.ed->selections() == before); CHECK(f.text() == "ά\nZ");
    REQUIRE(f.ed->execute(C::Redo)); CHECK(f.text() == "[ά]\nZ[]");
}

TEST_CASE("controller brackets: Backspace removes only empty generated pairs atomically") {
    Fixture f("", {.auto_match_enabled = true});
    f.ed->type("("); f.ed->type("[");
    CHECK(f.text() == "([])");
    REQUIRE(f.ed->execute(C::DeleteBackward)); CHECK(f.text() == "()"); CHECK(f.head() == 1);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "([])"); CHECK(f.head() == 2);
    REQUIRE(f.ed->execute(C::Redo)); CHECK(f.text() == "()");
    REQUIRE(f.ed->execute(C::DeleteBackward)); CHECK(f.text().empty());
    Fixture literal("()", {.auto_match_enabled = true});
    literal.caret(1); REQUIRE(literal.ed->execute(C::DeleteBackward)); CHECK(literal.text() == ")");
}

TEST_CASE("controller brackets: skips and literal insertions coexist in one multicursor edit") {
    Fixture f("\n)", {.auto_match_enabled = true});
    f.ed->type("(");
    const SelectionSet before({Selection::caret(1), Selection::caret(3)}, 1);
    f.ed->set_selections(before); f.ed->type(")");
    CHECK(f.text() == "()\n))"); CHECK(f.heads() == std::vector<std::size_t>{2, 4});
    CHECK(f.ed->selections().primary_index() == 1);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "()\n)"); CHECK(f.ed->selections() == before);
    REQUIRE(f.doc->auto_pairs().at_closer(1));
}

TEST_CASE("controller brackets: pasted and programmatic input do not generate or skip pairs") {
    Fixture f("", {.auto_match_enabled = true});
    f.clipboard.set_text("("); REQUIRE(f.ed->execute(C::Paste)); CHECK(f.text() == "(");
    f.ed->insert("["); CHECK(f.text() == "([");
    CHECK(f.doc->auto_pairs().all().empty());
    f.ed->type("{"); CHECK(f.text() == "([{}");
    f.ed->insert("}"); CHECK(f.text() == "([{}}");
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "([{}");
}

TEST_CASE("controller brackets: split views share ownership and foreign edits move it") {
    const EditorOptions options{.auto_match_enabled = true};
    Fixture f("", options);
    EditorController other(f.doc, f.measurer, f.clipboard, options);
    f.ed->type("("); other.set_selections(SelectionSet(Selection::caret(1)));
    other.type(")"); CHECK(f.text() == "()"); CHECK(other.selections().primary().head == 2);
    REQUIRE(f.doc->insert(0, "α"));
    CHECK(f.head() == 3); f.ed->type(")"); CHECK(f.text() == "α()"); CHECK(f.head() == 4);
    REQUIRE(other.execute(C::Undo)); CHECK(f.text() == "()");
    REQUIRE(f.doc->auto_pairs().at_closer(1));
}

TEST_CASE("controller brackets: read-only input preserves text, selections and ownership") {
    Fixture f("", {.auto_match_enabled = true, .indent_brackets = true});
    f.ed->type("{"); const auto before = f.ed->selections();
    f.doc->set_read_only(true); const auto version = f.doc->version();
    f.ed->type("}"); CHECK(f.ed->selections() == before); CHECK_FALSE(f.ed->last_error().empty());
    CHECK_FALSE(f.ed->execute(C::DeleteBackward));
    f.ed->execute(C::Newline);
    CHECK(f.text() == "{}"); CHECK(f.doc->version() == version); CHECK(f.ed->selections() == before);
    REQUIRE(f.doc->auto_pairs().at_closer(1));
}

TEST_CASE("controller brackets: disabled matching leaves generated closers literal") {
    Fixture f("", {.auto_match_enabled = true});
    f.ed->type("(");
    f.ed->set_options({.auto_match_enabled = false});
    f.ed->type(")"); CHECK(f.text() == "())");
    f.ed->type("["); CHECK(f.text() == "()[)");
}

TEST_CASE("controller brackets: Enter expands adjacent pairs with the configured indentation") {
    for (const bool tabs : {false, true}) {
        const std::string base = tabs ? "\t" : "    ";
        const std::string unit = base;
        Fixture f(base + "{}", {.indent = {.use_tabs = tabs, .width = 4}, .indent_brackets = true});
        f.caret(base.size() + 1);
        REQUIRE(f.ed->execute(C::Newline));
        CHECK(f.text() == base + "{\n" + base + unit + "\n" + base + "}");
        CHECK(f.head() == base.size() + 2 + base.size() + unit.size());
        REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == base + "{}");
        CHECK(f.head() == base.size() + 1);
        REQUIRE(f.ed->execute(C::Redo)); CHECK(f.doc->text().line_of_offset(f.head()) == 1);
    }
}

TEST_CASE("controller brackets: Enter options and selections preserve literal newline behavior") {
    for (const auto& options : {EditorOptions{.auto_indent = false, .indent_brackets = true},
                               EditorOptions{.indent_brackets = false}}) {
        Fixture f("{}", options); f.caret(1); f.ed->execute(C::Newline); CHECK(f.text() == "{\n}");
    }
    Fixture f("{x}", {.indent_brackets = true});
    f.ed->set_selections(SelectionSet(Selection::range(1, 2)));
    f.ed->execute(C::Newline); CHECK(f.text() == "{\n}");
}

TEST_CASE("controller brackets: Enter at multiple pairs preserves primary and atomic undo") {
    Fixture f("{}\n  []", {.indent_brackets = true});
    const SelectionSet before({Selection::caret(1), Selection::caret(6)}, 1);
    f.ed->set_selections(before); f.ed->execute(C::Newline);
    CHECK(f.text() == "{\n    \n}\n  [\n      \n  ]");
    CHECK(f.heads() == std::vector<std::size_t>{6, 19});
    CHECK(f.ed->selections().primary_index() == 1);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.ed->selections() == before); CHECK(f.text() == "{}\n  []");
}

TEST_CASE("controller brackets: generated endpoints joining other graphemes are not split") {
    Fixture f("", {.auto_match_enabled = true});
    f.ed->type("("); REQUIRE(f.doc->insert(2, "́"));
    REQUIRE(f.ed->execute(C::DeleteBackward)); CHECK(f.text() == ")́");
    Fixture prefix("؀", {.auto_match_enabled = true});
    prefix.caret(prefix.doc->text().size()); prefix.ed->type("(");
    REQUIRE(prefix.ed->execute(C::DeleteBackward)); CHECK(prefix.text() == ")");
}

TEST_CASE("controller syntax indent: Python suites, comments, return and Undo") {
    Fixture f("  if ready: # comment", {.indent_syntax = IndentSyntax::Python});
    f.caret(f.doc->text().size()); f.ed->execute(C::Newline);
    CHECK(f.text() == "  if ready: # comment\n      ");
    f.ed->type("return value"); f.ed->execute(C::Newline);
    CHECK(f.text() == "  if ready: # comment\n      return value\n  ");
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "  if ready: # comment\n      return value");
    REQUIRE(f.ed->execute(C::Redo)); CHECK(f.text().ends_with("\n  "));
}

TEST_CASE("controller syntax indent: spaced empty pairs expand atomically with cursor restoration") {
    Fixture f("  {  }", {.indent_brackets = true, .indent_syntax = IndentSyntax::Cpp});
    f.caret(3); f.ed->execute(C::Newline);
    CHECK(f.text() == "  {\n      \n  }"); CHECK(f.head() == 10);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "  {  }"); CHECK(f.head() == 3);
    REQUIRE(f.ed->execute(C::Redo)); CHECK(f.text() == "  {\n      \n  }"); CHECK(f.head() == 10);
}

TEST_CASE("controller syntax indent: typed closing brackets align with literal input and paired skips") {
    Fixture f("  if (x) {\n        ", {.indent_syntax = IndentSyntax::Cpp});
    f.caret(f.doc->text().size()); const auto before = f.ed->selections();
    f.ed->type("}"); CHECK(f.text() == "  if (x) {\n  }");
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "  if (x) {\n        "); CHECK(f.ed->selections() == before);
    Fixture paired("", {.auto_match_enabled = true, .indent_brackets = true, .indent_syntax = IndentSyntax::Cpp});
    paired.ed->type("{"); paired.ed->execute(C::Newline);
    paired.ed->execute(C::CursorDown); paired.ed->execute(C::CursorHome); paired.ed->execute(C::Indent);
    CHECK(paired.text() == "{\n    \n    }");
    paired.ed->type("}"); CHECK(paired.text() == "{\n    \n}"); CHECK(paired.head() == paired.doc->text().size());
    REQUIRE(paired.ed->execute(C::Undo)); CHECK(paired.text() == "{\n    \n    }");
    REQUIRE(paired.doc->auto_pairs().at_closer(11));
}

TEST_CASE("controller syntax indent: multicursor closing alignment is one undo with primary preservation") {
    Fixture f("{\n        \n}\n  (\n        ", {.indent_syntax = IndentSyntax::Cpp});
    const SelectionSet before({Selection::caret(10), Selection::caret(25)}, 1);
    f.ed->set_selections(before); f.ed->type("}");
    CHECK(f.text() == "{\n}\n}\n  (\n        }");
    CHECK(f.ed->selections().primary_index() == 1);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.ed->selections() == before);
    Fixture lines("if x:\nif y:", {.indent = {.width = 2}, .indent_syntax = IndentSyntax::Python});
    lines.caret(5); lines.ed->execute(C::AddCursorBelow);
    REQUIRE(lines.ed->selections().size() == 2);
    lines.ed->execute(C::Newline);
    CHECK(lines.text() == "if x:\n  \nif y:\n  ");
    REQUIRE(lines.ed->execute(C::Undo)); CHECK(lines.text() == "if x:\nif y:");
}

TEST_CASE("controller syntax indent: same-line cursors keep their edits disjoint") {
    Fixture f("{\n        ", {.indent_syntax = IndentSyntax::Cpp});
    f.carets({4, 8}); f.ed->type("}");
    CHECK(f.text() == "{\n  }    }  ");
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "{\n        ");
}

TEST_CASE("controller syntax indent: foreign edits and split undo invalidate lexical checkpoints") {
    const EditorOptions options{.indent_syntax = IndentSyntax::Python};
    Fixture f("if ready:", options); EditorController other(f.doc, f.measurer, f.clipboard, options);
    f.caret(f.doc->text().size()); f.ed->execute(C::Newline);
    REQUIRE(other.execute(C::Undo)); CHECK(f.text() == "if ready:");
    REQUIRE(f.doc->insert(0, "# ")); f.caret(f.doc->text().size());
    f.ed->execute(C::Newline); CHECK(f.text() == "# if ready:\n");
}

TEST_CASE("controller syntax indent: language changes, disabled options and literal inserts") {
    Fixture f("if ready:", {.indent_syntax = IndentSyntax::Cpp});
    f.caret(f.doc->text().size()); f.ed->execute(C::Newline); CHECK(f.text() == "if ready:\n");
    f.ed->execute(C::Undo); f.ed->set_options({.indent_syntax = IndentSyntax::Python});
    f.ed->execute(C::Newline); CHECK(f.text() == "if ready:\n    ");
    f.ed->execute(C::Undo); f.ed->set_options({.smart_indent = false, .indent_syntax = IndentSyntax::Python});
    f.ed->execute(C::Newline); CHECK(f.text() == "if ready:\n");
    Fixture literal("{\n        ", {.indent_syntax = IndentSyntax::Cpp});
    literal.caret(literal.doc->text().size()); literal.ed->insert("}");
    CHECK(literal.text() == "{\n        }");
}

TEST_CASE("controller syntax indent: strings and comments suppress structural pair expansion") {
    for (const auto& source : {std::string("// {}"), std::string("auto s = \"{}\";"), std::string("/* {} */")}) {
        Fixture f(source, {.indent_brackets = true, .indent_syntax = IndentSyntax::Cpp});
        f.caret(source.find('{') + 1); f.ed->execute(C::Newline);
        auto expected = source; expected.insert(source.find('{') + 1, "\n"); CHECK(f.text() == expected);
    }
}
#endif

TEST_CASE("controller: delete and duplicate lines") {
    Fixture f("a\nb\nc");
    f.caret(2);
    f.ed->execute(C::DuplicateLine);
    CHECK(f.text() == "a\nb\nb\nc");
    CHECK(f.head() == 4);  // курсор в нижней копии
    f.ed->execute(C::DeleteLine);
    CHECK(f.text() == "a\nb\nc");
    f.caret(4);  // последняя строка без '\n'
    f.ed->execute(C::DeleteLine);
    CHECK(f.text() == "a\nb");
    f.ed->set_selections(SelectionSet(Selection::range(0, 3)));
    f.ed->execute(C::DeleteLine);
    CHECK(f.text().empty());
}

TEST_CASE("controller: clipboard") {
    SUBCASE("copy and paste a selection") {
        Fixture f("hello world");
        f.ed->set_selections(SelectionSet(Selection::range(0, 5)));
        f.ed->execute(C::Copy);
        CHECK(f.clipboard.text() == "hello");
        f.caret(11);
        f.ed->execute(C::Paste);
        CHECK(f.text() == "hello worldhello");
    }
    SUBCASE("copy without selection copies the line; paste goes above the caret line") {
        Fixture f("first\nsecond");
        f.caret(2);
        f.ed->execute(C::Copy);
        CHECK(f.clipboard.text() == "first\n");
        f.caret(9);
        f.ed->execute(C::Paste);
        CHECK(f.text() == "first\nfirst\nsecond");
        CHECK(f.head() == 15);  // курсор остался на своём месте в «second»
    }
    SUBCASE("cut without selection cuts the line") {
        Fixture f("a\nb\nc");
        f.caret(2);
        f.ed->execute(C::Cut);
        CHECK(f.text() == "a\nc");
        CHECK(f.clipboard.text() == "b\n");
    }
    SUBCASE("multi-cursor copy spreads back on paste") {
        Fixture f("x1 x2 x3");
        f.ed->set_selections(SelectionSet({Selection::range(0, 2), Selection::range(3, 5), Selection::range(6, 8)}));
        f.ed->execute(C::Copy);
        CHECK(f.clipboard.text() == "x1\nx2\nx3");
        f.carets({0, 3, 6});
        f.ed->execute(C::Paste);
        CHECK(f.text() == "x1x1 x2x2 x3x3");
    }
    SUBCASE("external text with N lines spreads over N cursors") {
        Fixture f("a\nb");
        f.carets({1, 3});
        f.clipboard.set_text("1\n2\n");
        f.ed->execute(C::Paste);
        CHECK(f.text() == "a1\nb2");
    }
}

TEST_CASE("controller: mouse") {
    Fixture f("alpha beta\ngamma");
    f.ed->mouse_down(32, 5, 1, platform::kModNone);  // строка 0, x 32 → ближе к колонке 3
    CHECK(f.ed->selections().primary() == Selection::caret(3));
    f.ed->mouse_drag(85, 25);  // строка 1, колонка 8 → конец строки (5)
    CHECK(f.ed->selections().primary() == Selection::range(3, 16));
    f.ed->mouse_up();
    CHECK_FALSE(f.ed->dragging());

    SUBCASE("shift+click extends") {
        f.caret(2);
        f.ed->mouse_down(70, 5, 1, platform::kModShift);
        CHECK(f.ed->selections().primary() == Selection::range(2, 7));
    }
    SUBCASE("double click selects a word, dragging extends by words") {
        f.ed->mouse_down(15, 5, 2, platform::kModNone);
        CHECK(f.ed->selections().primary() == Selection::range(0, 5));
        f.ed->mouse_drag(72, 5);
        CHECK(f.ed->selections().primary() == Selection::range(0, 10));
    }
    SUBCASE("triple click selects the line") {
        f.ed->mouse_down(15, 5, 3, platform::kModNone);
        CHECK(f.ed->selections().primary() == Selection::range(0, 11));
    }
    SUBCASE("ctrl+click adds a cursor") {
        f.caret(0);
        f.ed->mouse_down(20, 25, 1, platform::kModCtrl);
        CHECK(f.ed->selections().size() == 2);
        CHECK(f.ed->selections().primary() == Selection::caret(13));
    }
    SUBCASE("clicks below the text land on the last line") {
        f.ed->mouse_down(1000, 1000, 1, platform::kModNone);
        CHECK(f.head() == f.doc->text().size());
    }
}

TEST_CASE("controller: reveal keeps the caret visible") {
    std::string text;
    for (int i = 0; i < 50; ++i) text += std::string(60, 'x') + "\n";
    Fixture f(text);
    f.caret(0);
    for (int i = 0; i < 20; ++i) f.ed->execute(C::CursorDown);
    const auto r = f.ed->primary_caret_rect();
    CHECK(r.y >= 0);
    CHECK(r.y + r.h <= 200);
    CHECK(r.y + r.h + (3 * 20) <= 200 + 0.01);  // и поле в 3 строки снизу
    f.ed->execute(C::CursorEnd);  // колонка 60 → 600 px > ширины вида 400
    CHECK(f.ed->scroll_x() > 0);
    const auto r2 = f.ed->primary_caret_rect();
    CHECK(r2.x <= 400);
    f.ed->scroll_by(0, -1e6F);
    CHECK(f.ed->scroll_y() == 0);
}

TEST_CASE("controller: Ctrl+D starts with the word, then matches whole words") {
    Fixture f("foo foobar foo");
    f.caret(1);
    f.ed->execute(C::AddNextOccurrence);
    CHECK(f.ed->selections().primary() == Selection::range(0, 3));
    f.ed->execute(C::AddNextOccurrence);
    CHECK(f.ed->selections().primary() == Selection::range(11, 14));  // "foobar" пропущен
    CHECK(f.ed->execute(C::CollapseSelections));
    CHECK(f.ed->selections().size() == 1);
    CHECK(f.ed->execute(C::CollapseSelections));   // непустое → каретка
    CHECK_FALSE(f.ed->execute(C::CollapseSelections));  // уже нечего
}

TEST_CASE("controller: undo restores carets; external edits move them") {
    Fixture f("abc");
    f.caret(3);
    f.ed->type("d");
    f.ed->execute(C::Undo);
    CHECK(f.text() == "abc");
    CHECK(f.head() == 3);

    const std::uint64_t rev = f.ed->revision();
    REQUIRE(f.doc->insert(0, ">>"));  // правка «снаружи» (другой вид, плагин)
    CHECK(f.head() == 5);
    CHECK(f.ed->revision() > rev);
}

TEST_CASE("controller: IME preedit does not touch the document") {
    Fixture f("x");
    f.caret(1);
    f.ed->set_preedit("にほ", 2);
    CHECK(f.text() == "x");
    CHECK(f.ed->preedit() == "にほ");
    f.ed->type("日本");
    CHECK(f.text() == "x日本");
    CHECK(f.ed->preedit().empty());
}

TEST_CASE("controller: autoscroll while dragging outside the text area") {
    std::string text;
    for (int i = 0; i < 200; ++i) text += "line\n";
    Fixture f(text);
    f.ed->mouse_down(5, 5, 1, platform::kModNone);
    CHECK_FALSE(f.ed->drag_autoscroll(100, 100, 0.016F));  // внутри — не прокручиваем

    float last = f.ed->scroll_y();
    for (int tick = 0; tick < 30; ++tick) REQUIRE(f.ed->drag_autoscroll(100, 260, 0.05F));  // 60 px ниже края
    CHECK(f.ed->scroll_y() > last);
    const std::size_t head_line = f.doc->text().line_of_offset(f.head());
    const auto [first, lastv] = f.ed->visible_lines();
    CHECK(head_line >= first);
    CHECK(head_line <= lastv);  // голова выделения остаётся на экране
    CHECK(f.ed->selections().primary().anchor == 0);

    // Дальше от края — быстрее.
    const float before = f.ed->scroll_y();
    f.ed->drag_autoscroll(100, 210, 0.1F);
    const float slow = f.ed->scroll_y() - before;
    const float before2 = f.ed->scroll_y();
    f.ed->drag_autoscroll(100, 400, 0.1F);
    CHECK(f.ed->scroll_y() - before2 > slow);

    // Обратно вверх.
    last = f.ed->scroll_y();
    f.ed->drag_autoscroll(100, -50, 0.1F);
    CHECK(f.ed->scroll_y() < last);
    f.ed->mouse_up();
    CHECK_FALSE(f.ed->drag_autoscroll(100, -50, 0.1F));  // без протягивания — ничего
}

TEST_CASE("controller: soft wrap") {
    // Вид 400 px → ширина переноса 390 px = 39 ячеек.
    Fixture f(std::string(100, 'a') + "\nshort\n" + std::string(30, 'b'));
    f.caret(5);
    CHECK(f.ed->execute(C::ToggleWordWrap));
    REQUIRE(f.ed->word_wrap_active());
    CHECK(f.ed->line_wrap(0).rows() == 3);  // 100 символов: ряды по 39
    CHECK(f.ed->first_row(1) == 3);
    CHECK(f.ed->line_top(2) == doctest::Approx(4 * 20));

    SUBCASE("vertical movement goes through visual rows") {
        f.ed->execute(C::CursorDown);
        CHECK(f.head() == 44);  // второй ряд той же строки, та же колонка
        f.ed->execute(C::CursorDown);
        CHECK(f.head() == 83);
        f.ed->execute(C::CursorDown);
        CHECK(f.head() == 106);  // «short», колонка 5 → конец строки
        f.ed->execute(C::CursorUp);
        CHECK(f.head() == 83);  // колонка 5 восстановлена из goal
        CHECK(f.ed->primary_caret_rect().y == doctest::Approx(40));
    }
    SUBCASE("mouse hits the right row") {
        f.ed->mouse_down(52, 25, 1, platform::kModNone);
        CHECK(f.head() == 44);
        f.ed->mouse_down(1000, 25, 1, platform::kModNone);
        CHECK(f.head() == 77);  // конец ряда-продолжения — последний символ ряда
        f.ed->mouse_down(1000, 45, 1, platform::kModNone);
        CHECK(f.head() == 100);  // последний ряд — до конца строки
    }
    SUBCASE("typing re-wraps the line") {
        f.caret(f.doc->text().size());
        CHECK(f.ed->line_wrap(2).rows() == 1);
        f.ed->type(std::string(20, 'c'));
        CHECK(f.ed->line_wrap(2).rows() == 2);
        CHECK(f.ed->primary_caret_rect().y == doctest::Approx((5 * 20) - f.ed->scroll_y()));
    }
    SUBCASE("no horizontal scrolling while wrapping") {
        f.ed->scroll_by(500, 0);
        CHECK(f.ed->scroll_x() == 0);
    }
    SUBCASE("turning wrap off restores one row per line") {
        f.ed->execute(C::ToggleWordWrap);
        CHECK_FALSE(f.ed->word_wrap_active());
        CHECK(f.ed->first_row(1) == 1);
        f.ed->execute(C::CursorEnd);
        CHECK(f.ed->scroll_x() > 0);  // снова прокручивается вбок
    }
}

TEST_CASE("controller: whitespace display updates the view without changing editing state") {
    Fixture f("a  b\tc  \n");
    f.ed->set_selections(SelectionSet({Selection::range(1, 3), Selection::caret(6)}));
    const auto selections = f.ed->selections();
    const auto version = f.doc->version();
    const auto revision = f.ed->revision();
    REQUIRE(f.ed->execute(C::ToggleWhitespace));
    CHECK(f.ed->options().draw_white_space == WhitespaceMode::All);
    CHECK(f.ed->revision() > revision);
    REQUIRE(f.ed->execute(C::ToggleWhitespace));
    CHECK(f.ed->options().draw_white_space == WhitespaceMode::None);
    auto options = f.ed->options(); options.draw_white_space = WhitespaceMode::Selection;
    f.ed->set_options(options);
    REQUIRE(f.ed->execute(C::ToggleWhitespace));
    CHECK(f.ed->options().draw_white_space == WhitespaceMode::None);
    CHECK(f.ed->selections() == selections);
    CHECK(f.doc->version() == version);
    CHECK_FALSE(f.doc->can_undo());
}

TEST_CASE("controller: column selection with Alt+Shift+drag") {
    // Колоночные выделения хранят goal (колонку для движения ↑/↓) — сравниваем концы.
    const auto ends = [](const Selection& s) { return std::pair{s.anchor, s.head}; };
    using P = std::pair<std::size_t, std::size_t>;
    Fixture f("abcdef\nab\na\nabcdefgh");
    const auto mods = static_cast<platform::Modifiers>(platform::kModAlt | platform::kModShift);
    f.ed->mouse_down(10, 5, 1, mods);  // строка 0, колонка 1
    f.ed->mouse_drag(40, 65);          // строка 3, колонка 4
    const SelectionSet& s = f.ed->selections();
    REQUIRE(s.size() == 4);
    CHECK(ends(s[0]) == P{1, 4});
    CHECK(ends(s[1]) == P{8, 9});    // «ab» короче правого края — до конца строки
    CHECK(ends(s[2]) == P{11, 11});  // «a» короче левого края — каретка в конце строки
    CHECK(ends(s[3]) == P{13, 16});
    CHECK(s.primary_index() == 3);   // основное — где мышь
    CHECK(s[0].goal != Selection::kNoGoal);

    f.ed->mouse_up();
    f.ed->type("X");
    CHECK(f.text() == "aXef\naX\naX\naXefgh");

    SUBCASE("dragging leftwards reverses the selections") {
        Fixture g("abcdef\nabcdef");
        g.ed->mouse_down(50, 5, 1, mods);
        g.ed->mouse_drag(10, 25);
        REQUIRE(g.ed->selections().size() == 2);
        CHECK(ends(g.ed->selections()[1]) == P{12, 8});
        CHECK(g.ed->selections()[1].reversed());
    }
    SUBCASE("zero-width column gives a caret per row") {
        Fixture g("aaaa\nbbbb\ncccc");
        g.ed->mouse_down(20, 5, 1, mods);
        g.ed->mouse_drag(20, 45);
        CHECK(g.ed->selections().size() == 3);
        g.ed->type("|");
        CHECK(g.text() == "aa|aa\nbb|bb\ncc|cc");
    }
}

TEST_CASE("controller: keyboard column grows, shrinks and crosses its anchor") {
    Fixture f("abcde\nx\nABCDE");
    f.caret(2);
    f.ed->execute(C::ColumnSelectRight);
    f.ed->execute(C::ColumnSelectDown);
    f.ed->execute(C::ColumnSelectDown);
    CHECK(f.heads() == std::vector<std::size_t>{3, 7, 11});
    CHECK(f.ed->selections().primary_index() == 2);
    f.ed->execute(C::ColumnSelectUp);
    f.ed->execute(C::ColumnSelectLeft);
    CHECK(f.heads() == std::vector<std::size_t>{2, 7});
    f.ed->execute(C::ColumnSelectLeft);
    f.ed->execute(C::ColumnSelectDown);
    REQUIRE(f.ed->selections().size() == 3);
    CHECK(f.ed->selections()[0].reversed());
    CHECK(f.ed->selections()[2].reversed());
    f.ed->type("!");
    CHECK(f.text() == "a!cde\nx!\nA!CDE");
    f.ed->execute(C::Undo);
    CHECK(f.text() == "abcde\nx\nABCDE");
    // После правки новый прямоугольник начинается у основной каретки.
    f.ed->execute(C::ColumnSelectUp);
    CHECK(f.heads() == std::vector<std::size_t>{7, 9});
    CHECK(f.ed->selections().primary_index() == 0);
}

TEST_CASE("controller: keyboard column projects tabs and graphemes onto visual rows") {
    Fixture f("12345678abcdefgh\n\tZ\né2345678", {.word_wrap = true});
    f.ed->set_viewport(90, 200);
    f.caret(3);
    f.ed->execute(C::ColumnSelectRight);
    f.ed->execute(C::ColumnSelectDown);
    f.ed->execute(C::ColumnSelectDown);
    f.ed->execute(C::ColumnSelectDown);
    REQUIRE(f.ed->selections().size() == 4);
    CHECK(f.ed->selections()[2].empty());  // Обе границы ближе к правому краю таба.
    f.ed->type("|");
    CHECK(f.text() == "123|5678abc|efgh\n\t|Z\né23|5678");
    f.ed->execute(C::Undo);
    f.caret(7);
    f.ed->execute(C::ColumnSelectRight);
    CHECK(f.head() == 8);
    CHECK(f.ed->selections().primary().row_end);
    f.ed->execute(C::ColumnSelectDown);
    f.ed->type("!");
    CHECK(f.text() == "1234567!abcdefg!\n\tZ\né2345678");
}

TEST_CASE("controller: keyboard column starts afresh after selection or geometry changes") {
    Fixture f("1234\n1234\n1234");
    f.caret(1);
    f.ed->execute(C::ColumnSelectDown);
    SUBCASE("mouse caret") {
        f.ed->mouse_down(20, 45, 1, platform::kModNone);
        f.ed->mouse_up();
        f.ed->execute(C::ColumnSelectUp);
        CHECK(f.heads() == std::vector<std::size_t>{7, 12});
    }
    SUBCASE("keyboard takes over an active mouse drag") {
        f.ed->mouse_down(20, 45, 1, platform::kModNone);
        f.ed->execute(C::ColumnSelectUp);
        f.ed->mouse_drag(0, 0);
        CHECK_FALSE(f.ed->dragging());
        CHECK(f.heads() == std::vector<std::size_t>{7, 12});
    }
    SUBCASE("external selection") {
        f.caret(13);
        f.ed->execute(C::ColumnSelectLeft);
        CHECK(f.heads() == std::vector<std::size_t>{12});
    }
    SUBCASE("external edit") {
        REQUIRE(f.doc->insert(0, "x\n"));
        f.ed->execute(C::ColumnSelectRight);
        CHECK(f.heads() == std::vector<std::size_t>{9});
    }
    SUBCASE("wrap width") {
        f.ed->set_viewport(90, 200);
        f.ed->execute(C::ColumnSelectRight);
        CHECK(f.heads() == std::vector<std::size_t>{7});
    }
}

TEST_CASE("controller: highlights follow edits; touched ones disappear") {
    Fixture f("foo bar foo baz foo");
    f.ed->set_highlights({{0, 3}, {8, 11}, {16, 19}});
    f.caret(4);
    f.ed->type("XY");  // перед вторым и третьим — они сдвигаются
    CHECK(f.ed->highlights() == std::vector<TextRange>{{0, 3}, {10, 13}, {18, 21}});
    f.caret(11);
    f.ed->type("!");  // внутри второго — он исчезает
    CHECK(f.ed->highlights() == std::vector<TextRange>{{0, 3}, {19, 22}});
    f.ed->set_highlights({});
    CHECK(f.ed->highlights().empty());
}

TEST_CASE("controller: a read-only document refuses typing with a message") {
    Fixture f("abc");
    f.doc->set_read_only(true);
    f.caret(3);
    f.ed->type("d");
    CHECK(f.text() == "abc");
    CHECK(f.ed->last_error().find("read-only") != std::string::npos);
}

TEST_CASE("controller: the tab is drawn with the view's indent width") {
    Fixture f("\tx", EditorOptions{.indent = {.use_tabs = true, .width = 4}});
    f.caret(1);
    CHECK(f.ed->primary_caret_rect().x == doctest::Approx(40));
    EditorOptions o = f.ed->options();
    o.indent.width = 8;  // например, "[go]": { "tab_size": 8 }
    f.ed->set_options(o);
    CHECK(f.measurer.tab_width() == 8);
    CHECK(f.ed->primary_caret_rect().x == doctest::Approx(80));
}

#if B3ED_WITH_TOOLS
TEST_CASE("controller comments: marker follows indentation, Unicode cursors and atomic undo") {
    Fixture f("  привет\n", {.line_comment = "//"}); f.caret(4);
    const auto original = f.ed->selections();
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "  // привет\n"); CHECK(f.head() == 7);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "  привет\n"); CHECK(f.ed->selections() == original);
    CHECK_FALSE(f.doc->can_undo());
    REQUIRE(f.ed->execute(C::Redo)); CHECK(f.text() == "  // привет\n");
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "  привет\n"); CHECK(f.head() == 4);
}
TEST_CASE("controller comments: selection ending at the next line excludes it in both directions") {
    for (const bool reversed : {false, true}) {
        Fixture f("a\n\n  b\nc", {.line_comment = "//"});
        f.ed->set_selections(SelectionSet(Selection::range(reversed ? 7 : 0, reversed ? 0 : 7)));
        const auto original = f.ed->selections();
        REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "// a\n\n  // b\nc");
        CHECK(f.ed->selections().primary().reversed() == reversed);
        REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "a\n\n  b\nc");
        REQUIRE(f.ed->execute(C::Undo)); REQUIRE(f.ed->execute(C::Undo)); CHECK(f.ed->selections() == original);
    }
}
TEST_CASE("controller comments: whole-file selection includes the final unterminated line") {
    Fixture f("one\n  two", {.line_comment = "#"}); REQUIRE(f.ed->execute(C::SelectAll));
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "# one\n  # two");
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "one\n  two");
}
TEST_CASE("controller comments: several carets on the same line insert a single marker") {
    Fixture f("ab\ncd", {.line_comment = "//"}); f.carets({0, 1, 4});
    const auto original = f.ed->selections();
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "// ab\n// cd");
    CHECK(f.heads() == std::vector<std::size_t>{3, 4, 10});
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "ab\ncd"); CHECK(f.ed->selections() == original);
}
TEST_CASE("controller comments: mixed blocks add one level and round trip without dropping comments") {
    Fixture f("// first\n  second\n\n", {.line_comment = "//"}); REQUIRE(f.ed->execute(C::SelectAll));
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "// // first\n  // second\n\n");
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "// first\n  second\n\n");
}
TEST_CASE("controller comments: empty and whitespace-only lines can start a comment") {
    SUBCASE("empty file") {
        Fixture f("", {.line_comment = "#"}); REQUIRE(f.ed->execute(C::ToggleLineComment));
        CHECK(f.text() == "# "); CHECK(f.head() == 2);
        REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text().empty()); CHECK(f.head() == 0);
    }
    SUBCASE("blank block preserves original whitespace and trailing newline") {
        Fixture f(" \t\n  \n", {.line_comment = "#"}); REQUIRE(f.ed->execute(C::SelectAll));
        REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == " \t# \n  # \n");
        REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == " \t\n  \n");
    }
}
TEST_CASE("controller comments: uncomment removes at most one following space and preserves tabs") {
    Fixture f("  //foo\n\t//  bar\n//\tbaz\n", {.line_comment = "//"}); REQUIRE(f.ed->execute(C::SelectAll));
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "  foo\n\t bar\n\tbaz\n");
}
TEST_CASE("controller comments: unsupported syntax leaves text and history alone until configured") {
    Fixture f("abc"); f.caret(1); const auto original = f.ed->selections();
    CHECK_FALSE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "abc");
    CHECK(f.ed->selections() == original); CHECK_FALSE(f.doc->can_undo()); CHECK_FALSE(f.ed->last_error().empty());
    f.ed->set_options({.line_comment = "#"}); REQUIRE(f.ed->execute(C::ToggleLineComment));
    CHECK(f.text() == "# abc"); CHECK(f.ed->last_error().empty());
}
TEST_CASE("controller comments: read-only documents refuse the whole edit and preserve selections") {
    Fixture f("a\nb", {.line_comment = "//"}); REQUIRE(f.ed->execute(C::SelectAll));
    const auto original = f.ed->selections(); f.doc->set_read_only(true);
    CHECK_FALSE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "a\nb");
    CHECK(f.ed->selections() == original); CHECK_FALSE(f.doc->can_undo());
    CHECK(f.ed->last_error().find("read-only") != std::string::npos);
}
TEST_CASE("controller comments: other splits follow edits and undo in the same document") {
    Fixture f("abc", {.line_comment = "//"}); f.caret(1);
    EditorController other(f.doc, f.measurer, f.clipboard, {.line_comment = "//"});
    other.set_selections(SelectionSet(Selection::caret(2)));
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(other.selections().primary().head == 5);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(other.selections().primary().head == 2); CHECK(f.head() == 1);
}
#endif

TEST_CASE("controller graphemes: horizontal movement, Shift selection and deletion share boundaries") {
    Fixture f("Aé👩🏽‍💻🇷🇺Z");
    const std::vector<std::size_t> stops{1, 4, 19, 27, 28};
    for (const auto stop : stops) { REQUIRE(f.ed->execute(C::CursorRight)); CHECK(f.head() == stop); }
    REQUIRE(f.ed->execute(C::CursorLeft)); REQUIRE(f.ed->execute(C::SelectLeft));
    CHECK(f.ed->selections().primary() == Selection::range(27, 19));
    REQUIRE(f.ed->execute(C::DeleteBackward)); CHECK(f.text() == "Aé👩🏽‍💻Z");
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "Aé👩🏽‍💻🇷🇺Z");
}
TEST_CASE("controller graphemes: mouse, drag and vertical movement use complete clusters") {
    Fixture f("ab\nAéZ"); f.caret(1);
    REQUIRE(f.ed->execute(C::CursorDown)); CHECK(f.head() == 4);
    f.ed->mouse_down(19, 25, 1, platform::kModNone); f.ed->mouse_up(); CHECK(f.head() == 7);
    f.ed->mouse_down(11, 25, 1, platform::kModNone); CHECK(f.head() == 4);
    f.ed->mouse_drag(29, 25); f.ed->mouse_up(); REQUIRE(f.ed->execute(C::Copy)); CHECK(f.clipboard.text() == "éZ");
}
TEST_CASE("controller graphemes: typing next to combining marks places the caret after the new cluster") {
    Fixture f("́Z"); f.ed->type("e"); CHECK(f.text() == "éZ"); CHECK(f.head() == 3);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "́Z"); CHECK(f.head() == 0);
    REQUIRE(f.ed->execute(C::Redo)); CHECK(f.text() == "éZ"); CHECK(f.head() == 3);
    f.ed->set_selections(SelectionSet(Selection::range(1, 2))); f.ed->type("X");
    CHECK(f.text() == "XZ"); CHECK(f.head() == 1);
}
TEST_CASE("controller graphemes: a foreign edit joining characters aligns all split carets") {
    Fixture f("👩💻"); EditorController other(f.doc, f.measurer, f.clipboard);
    other.set_selections(SelectionSet(Selection::caret(4)));
    REQUIRE(f.doc->insert(4, "‍")); CHECK(f.text() == "👩‍💻"); CHECK(other.selections().primary().head == 11);
    REQUIRE(other.execute(C::DeleteBackward)); CHECK(f.text().empty());
}
TEST_CASE("controller graphemes: soft wrapping and rectangular dragging cannot split a ZWJ sequence") {
    Fixture f("a👩🏽‍💻b\nx👩🏽‍💻z", {.word_wrap = true}); f.ed->set_viewport(20, 200);
    for (std::size_t p = 0; p < 3; ++p) REQUIRE(f.ed->execute(C::CursorRight));
    CHECK(f.head() == 17);
    const auto mods = static_cast<platform::Modifiers>(platform::kModAlt | platform::kModShift);
    f.ed->mouse_down(11, 5, 1, mods); f.ed->mouse_drag(19, 45); f.ed->mouse_up();
    for (const auto& selection : f.ed->selections()) {
        CHECK(grapheme::is_boundary(f.doc->text(), selection.anchor)); CHECK(grapheme::is_boundary(f.doc->text(), selection.head));
    }
}

TEST_CASE("snippets: tab order, plain mirrors and a single atomic undo") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet("${2:second} ${1:first} $1 $0!"));
    CHECK(f.text() == "second first first !");
    REQUIRE(f.ed->snippet_active());
    CHECK(f.ed->selections().size() == 1);
    CHECK(f.ed->selections().primary().start() == 7);
    f.ed->type("é");
    CHECK(f.text() == "second é é !");
    REQUIRE(f.ed->execute(C::Undo));
    CHECK(f.text() == "second first first !");
    CHECK(f.ed->snippet_active());
    REQUIRE(f.ed->execute(C::Redo));
    CHECK(f.text() == "second é é !");
    CHECK(f.ed->snippet_active());
    REQUIRE(f.ed->execute(C::SnippetNext));
    CHECK(f.ed->selections().primary().start() == 0);
    f.ed->type("two");
    CHECK(f.text() == "two é é !");
    REQUIRE(f.ed->execute(C::SnippetPrevious));
    f.ed->type("one");
    CHECK(f.text() == "two one one !");
    f.ed->execute(C::SnippetNext);
    f.ed->execute(C::SnippetNext);
    CHECK_FALSE(f.ed->snippet_active());
    f.ed->type("end");
    CHECK(f.text() == "two one one end!");
}

TEST_CASE("snippets: adjacent empty mirrors and later fields keep independent markers") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet("$1$1${2:}$0!"));
    f.ed->type("a");
    CHECK(f.text() == "aa!");
    f.ed->type("b");
    CHECK(f.text() == "abab!");
    f.ed->execute(C::SnippetNext);
    f.ed->type("X");
    CHECK(f.text() == "ababX!");
    f.ed->execute(C::SnippetNext);
    f.ed->type("Z");
    CHECK(f.text() == "ababXZ!");
}

TEST_CASE("snippets: nested edits synchronize parent mirrors and preserve parent navigation") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet("${1:pre ${2:old} post} / $1 / $2$0"));
    f.ed->execute(C::SnippetNext);
    f.ed->type("new");
    CHECK(f.text() == "pre new post / pre new post / new");
    f.ed->execute(C::SnippetPrevious);
    CHECK(f.ed->selections().primary().length() == 12);
    f.ed->type("whole");
    CHECK(f.text() == "whole / whole / new");
    f.ed->execute(C::SnippetNext);
    CHECK(f.ed->selections().primary().start() == 16);
    f.ed->type("child");
    CHECK(f.text() == "whole / whole / child");
}

TEST_CASE("snippets: replacing a parent removes its obsolete nested tabstops") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet("${1:outer ${2:inner}}-${3:last}$0"));
    f.ed->type("new");
    f.ed->execute(C::SnippetNext);
    f.ed->type("end");
    CHECK(f.text() == "new-end");
    f.ed->execute(C::SnippetNext);
    CHECK_FALSE(f.ed->snippet_active());
}

TEST_CASE("snippets: transforms update on navigation including nested transform dependencies") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet(R"(${1:old} ${1/(.*)/${1:/upcase}/} ${2:end}$0)"));
    f.ed->type("new_name");
    CHECK(f.text() == "new_name OLD end");
    f.ed->execute(C::SnippetNext);
    CHECK(f.text() == "new_name NEW_NAME end");
    CHECK(f.ed->selections().primary().start() == 18);
    f.ed->type("done");
    f.ed->execute(C::SnippetPrevious);
    f.ed->type("x");
    f.ed->execute(C::SnippetNext);
    CHECK(f.text() == "x X done");
    Fixture nested("");
    REQUIRE(nested.ed->insert_snippet(R"(${1:pre ${2:v} ${2/(.*)/${1:/upcase}/}} | ${1/(.*)/${1:/upcase}/}$0)"));
    nested.ed->execute(C::SnippetNext);
    nested.ed->type("other");
    nested.ed->execute(C::SnippetNext);
    CHECK(nested.text() == "pre other OTHER | PRE OTHER OTHER");
}

TEST_CASE("snippets: choice cycling, mirrors and redo preserve the whole selection") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet("${1|one,two,three|}-$1$0"));
    REQUIRE(f.ed->snippet_choices());
    f.ed->execute(C::SnippetNextChoice);
    CHECK(f.text() == "two-two");
    f.ed->execute(C::SnippetPreviousChoice);
    CHECK(f.text() == "one-one");
    f.ed->execute(C::Undo);
    CHECK(f.text() == "two-two");
    f.ed->execute(C::Redo);
    CHECK(f.ed->snippet_active());
    CHECK(f.ed->selections().primary().length() == 3);
    f.ed->type("custom");
    CHECK(f.text() == "custom-custom");
}

TEST_CASE("snippets: each original cursor gets its own variables, fields and mirrors") {
    Fixture f("alpha\nbeta");
    f.ed->set_selections(SelectionSet({Selection::range(0,5), Selection::range(6,10)}, 1));
    REQUIRE(f.ed->insert_snippet("$CURSOR_NUMBER:${1:$TM_SELECTED_TEXT}=$1$0"));
    CHECK(f.text() == "1:alpha=alpha\n2:beta=beta");
    CHECK(f.ed->selections().primary_index() == 1);
    f.ed->type("x");
    CHECK(f.text() == "1:x=x\n2:x=x");
    f.ed->execute(C::SnippetNext);
    CHECK_FALSE(f.ed->snippet_active());
    CHECK(f.heads() == std::vector<std::size_t>{5,11});
    f.ed->type("!");
    CHECK(f.text() == "1:x=x!\n2:x=x!");
}

TEST_CASE("snippets: typing, literal paste, cut, grapheme deletion and newline mirror") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet("${1:é} | $1$0"));
    f.ed->execute(C::CursorRight);
    f.ed->execute(C::DeleteBackward);
    CHECK(f.text() == " | ");
    f.ed->type("e\xcc\x81");
    f.ed->execute(C::DeleteBackward);
    CHECK(f.text() == " | ");
    f.clipboard.set_text("(value)");
    f.ed->execute(C::Paste);
    CHECK(f.text() == "(value) | (value)");
    f.ed->execute(C::SnippetPrevious);
    f.ed->execute(C::Cut);
    CHECK(f.text() == " | ");
    f.ed->type("x");
    f.ed->execute(C::Newline);
    f.ed->type("y");
    CHECK(f.text() == "x\ny | x\ny");
}

TEST_CASE("snippets: external edits, escaping caret and explicit cancel end a session") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet("${1:x}-$1"));
    EditorController other(f.doc, f.measurer, f.clipboard);
    other.type("!");
    CHECK_FALSE(f.ed->snippet_active());
    REQUIRE(f.ed->insert_snippet("${1:x}-$1"));
    f.ed->execute(C::SnippetCancel);
    CHECK_FALSE(f.ed->snippet_active());
    REQUIRE(f.ed->insert_snippet("${1:x}-$1"));
    f.caret(f.doc->text().size());
    CHECK_FALSE(f.ed->snippet_active());
}

TEST_CASE("snippets: context, indentation, malformed input and read-only documents") {
    Fixture f("  word"); f.caret(6);
    f.ed->set_snippet_variables([] { return SnippetVariables{{"TM_FILENAME", "demo.cpp"}}; });
    REQUIRE(f.ed->insert_snippet("$TM_FILENAME:$TM_LINE_NUMBER:$TM_CURRENT_WORD\n\t${1:body}$0"));
    CHECK(f.text() == "  worddemo.cpp:1:word\n      body");
    const auto before = f.text();
    CHECK_FALSE(f.ed->insert_snippet("${1"));
    CHECK(f.text() == before);
    CHECK(f.ed->snippet_active());
    f.doc->set_read_only(true);
    CHECK_FALSE(f.ed->insert_snippet("${1:x}"));
    f.ed->type("X");
    CHECK(f.text() == before);
}

TEST_CASE("snippets: undo insertion, redo and nested-field restoration") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet("${1:outer ${2:inner}} ${3:last}$0"));
    f.ed->execute(C::Undo);
    CHECK(f.text().empty());
    CHECK_FALSE(f.ed->snippet_active());
    f.ed->execute(C::Redo);
    REQUIRE(f.ed->snippet_active());
    f.ed->type("replacement");
    f.ed->execute(C::Undo);
    REQUIRE(f.ed->snippet_active());
    f.ed->execute(C::SnippetNext);
    f.ed->type("child");
    CHECK(f.text() == "outer child last");
}

TEST_CASE("snippets: transformed mirrors before the source and empty adjacent transforms") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet(R"(${1/(.*)/${1:/upcase}/}:${1:old}$0)"));
    f.ed->type("new");
    f.ed->execute(C::SnippetNext);
    CHECK(f.text() == "NEW:new");
    CHECK(f.head() == 7);
    Fixture empty("");
    REQUIRE(empty.ed->insert_snippet(R"(${1/(.*)/${1:/upcase}/}$1${2:}$0!)"));
    empty.ed->type("ab");
    empty.ed->execute(C::SnippetNext);
    CHECK(empty.text() == "ABab!");
    empty.ed->type("X");
    CHECK(empty.text() == "ABabX!");
    empty.ed->execute(C::SnippetNext);
    CHECK(empty.head() == 5);
}

TEST_CASE("snippets: distributed paste keeps each cursor's mirrors independent") {
    Fixture f("\n"); f.carets({0,1});
    REQUIRE(f.ed->insert_snippet("${1:x}=$1$0"));
    f.clipboard.set_text("alpha\nbeta");
    f.ed->execute(C::Paste);
    CHECK(f.text() == "alpha=alpha\nbeta=beta");
    f.ed->execute(C::Undo);
    CHECK(f.text() == "x=x\nx=x");
    REQUIRE(f.ed->snippet_active());
    f.ed->execute(C::Redo);
    REQUIRE(f.ed->snippet_active());
    f.ed->execute(C::DeleteWordBackward);
    CHECK(f.text() == "=\n=");
    f.ed->type("z");
    CHECK(f.text() == "z=z\nz=z");
}

TEST_CASE("snippets: oversized mirrored edits fail without partial text or marker changes") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet("${1:old}-$1$0"));
    f.ed->type(std::string(kMaxSnippetBytes / 2 + 1, 'x'));
    CHECK(f.text() == "old-old");
    REQUIRE(f.ed->snippet_active());
    f.ed->type("new");
    CHECK(f.text() == "new-new");
    f.ed->execute(C::Indent);
    CHECK_FALSE(f.ed->snippet_active());
}

TEST_CASE("snippets: a no-op backspace preserves empty nested fields") {
    Fixture f("");
    REQUIRE(f.ed->insert_snippet("${1:${2:}}!$0"));
    f.ed->execute(C::DeleteBackward);
    CHECK(f.text() == "!");
    f.ed->execute(C::SnippetNext);
    REQUIRE(f.ed->snippet_active());
    f.ed->type("child");
    CHECK(f.text() == "child!");
}

#if B3ED_WITH_TOOLS
TEST_CASE("controller: Markdown lists continue, terminate and undo atomically") {
    const EditorOptions options{.indent = {.width = 2}, .indent_syntax = IndentSyntax::Markdown};
    for (const auto& [before, expected] : std::vector<std::pair<std::string, std::string>>{
        {"- пункт", "- пункт\n- "}, {"  + nested", "  + nested\n  + "},
        {"9. ordered", "9. ordered\n10. "}, {"3) ordered", "3) ordered\n4) "},
        {"- [x] done", "- [x] done\n- [ ] "}, {"- [ ] next", "- [ ] next\n- [ ] "},
        {"- ", ""}, {"  - [ ] ", ""}, {"9. ", ""},
    }) {
        CAPTURE(before);
        Fixture f(before, options); f.caret(before.size()); f.ed->execute(C::Newline);
        CHECK(f.text() == expected);
        f.ed->execute(C::Undo); CHECK(f.text() == before); CHECK(f.head() == before.size());
        f.ed->execute(C::Redo); CHECK(f.text() == expected);
    }
    Fixture inside("```md\n- code\n```", options); inside.caret(12); inside.ed->execute(C::Newline);
    CHECK(inside.text() == "```md\n- code\n\n```");
    Fixture code("    - code", options); code.caret(code.text().size()); code.ed->execute(C::Newline);
    CHECK(code.text() == "    - code\n    ");
    Fixture nested("- parent\n    - nested", options); nested.caret(nested.text().size()); nested.ed->execute(C::Newline);
    CHECK(nested.text() == "- parent\n    - nested\n    - ");
    Fixture disabled("- item", options); auto literal = options; literal.smart_indent = false; disabled.ed->set_options(literal);
    disabled.caret(6); disabled.ed->execute(C::Newline); CHECK(disabled.text() == "- item\n");
}
TEST_CASE("controller: Markdown indentation and checkboxes preserve selections and read-only") {
    const EditorOptions options{.indent = {.width = 2}, .indent_syntax = IndentSyntax::Markdown};
    Fixture f("- first\n- [ ] second", options); f.carets({7, 20});
    f.ed->execute(C::ToggleMarkdownTask); CHECK(f.text() == "- [ ] first\n- [x] second");
    f.ed->execute(C::Undo); CHECK(f.text() == "- first\n- [ ] second");
    f.ed->execute(C::Indent); CHECK(f.text() == "  - first\n  - [ ] second");
    f.ed->execute(C::Outdent); CHECK(f.text() == "- first\n- [ ] second");
    f.doc->set_read_only(true); f.ed->execute(C::ToggleMarkdownTask); CHECK(f.text() == "- first\n- [ ] second");
}

TEST_CASE("controller: disabling Markdown smart indentation keeps Tab at the caret") {
    const EditorOptions options{.indent = {.width = 4}, .smart_indent = false,
                                .indent_syntax = IndentSyntax::Markdown};
    Fixture f("- item", options);
    f.caret(6);
    f.ed->execute(C::Indent);
    CHECK(f.text() == "- item  ");
    f.ed->execute(C::Undo);
    CHECK(f.text() == "- item");
    CHECK(f.head() == 6);
    f.ed->execute(C::Newline);
    CHECK(f.text() == "- item\n");
}

TEST_CASE("controller: Java smart typing, text blocks and atomic undo") {
    const EditorOptions options{.indent_brackets = true, .indent_syntax = IndentSyntax::Java};
    Fixture f("  class Main {  }", options); f.caret(14); f.ed->execute(C::Newline);
    CHECK(f.text() == "  class Main {\n      \n  }"); CHECK(f.head() == 21);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "  class Main {  }"); CHECK(f.head() == 14);
    REQUIRE(f.ed->execute(C::Redo)); CHECK(f.text() == "  class Main {\n      \n  }");
    Fixture closing("  class Main {\n        ", options); closing.caret(closing.text().size()); closing.ed->type("}");
    CHECK(closing.text() == "  class Main {\n  }"); REQUIRE(closing.ed->execute(C::Undo)); CHECK(closing.text() == "  class Main {\n        ");
    Fixture literal("String s = \"\"\"\n    {", options); literal.caret(literal.text().size()); literal.ed->execute(C::Newline);
    CHECK(literal.text() == "String s = \"\"\"\n    {\n    ");
    Fixture multi("class A {\nclass B {", options); multi.carets({9, 19}); multi.ed->execute(C::Newline);
    CHECK(multi.text() == "class A {\n    \nclass B {\n    "); REQUIRE(multi.ed->execute(C::Undo)); CHECK(multi.text() == "class A {\nclass B {");
}
TEST_CASE("controller: XML tag typing and Enter preserve caret, undo and redo") {
    const EditorOptions options{.auto_match_enabled = true, .indent_brackets = true, .indent_syntax = IndentSyntax::Xml};
    Fixture f("  <p:root a='v'", options); f.caret(f.text().size()); f.ed->type(">");
    CHECK(f.text() == "  <p:root a='v'></p:root>"); CHECK(f.head() == 16);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "  <p:root a='v'");
    REQUIRE(f.ed->execute(C::Redo)); CHECK(f.head() == 16);
    f.ed->execute(C::Newline); CHECK(f.text() == "  <p:root a='v'>\n      \n  </p:root>"); CHECK(f.head() == 23);
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "  <p:root a='v'></p:root>"); CHECK(f.head() == 16);
    Fixture closing("  <root>\n        </root", options); closing.caret(closing.text().size()); closing.ed->type(">");
    CHECK(closing.text() == "  <root>\n  </root>"); REQUIRE(closing.ed->execute(C::Undo)); CHECK(closing.text() == "  <root>\n        </root");
}
TEST_CASE("controller: XML multicursors, selections and literal inserts do not overlap") {
    const EditorOptions options{.auto_match_enabled = true, .indent_brackets = true, .indent_syntax = IndentSyntax::Xml};
    Fixture f("<a\n<b", options); f.carets({2, 5}); f.ed->type(">");
    CHECK(f.text() == "<a></a>\n<b></b>"); CHECK(f.heads() == std::vector<std::size_t>{3, 11});
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "<a\n<b"); REQUIRE(f.ed->execute(C::Redo));
    f.ed->execute(C::Newline); CHECK(f.text() == "<a>\n    \n</a>\n<b>\n    \n</b>");
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "<a></a>\n<b></b>");
    Fixture literal("<root", options); literal.caret(5); literal.ed->insert(">"); CHECK(literal.text() == "<root>");
    Fixture pasted("<root", options); pasted.caret(5); pasted.clipboard.set_text(">"); pasted.ed->execute(C::Paste); CHECK(pasted.text() == "<root>");
    Fixture selected("<rootNAME", options); selected.ed->set_selections(SelectionSet(Selection::range(5, 9))); selected.ed->type(">"); CHECK(selected.text() == "<root>");
    Fixture readonly("<root", options); readonly.caret(5); readonly.doc->set_read_only(true); readonly.ed->type(">"); CHECK(readonly.text() == "<root");
}
TEST_CASE("controller: XML settings and non-tag contexts keep input literal") {
    const EditorOptions options{.auto_match_enabled = true, .indent_brackets = true, .indent_syntax = IndentSyntax::Xml};
    for (const auto source : {"<!-- <root", "<![CDATA[<root", "<root a='v", "<root/", "<?xml version='1.0'"}) {
        Fixture f(source, options); f.caret(f.text().size()); f.ed->type(">"); CHECK(f.text() == std::string(source) + ">");
    }
    auto disabled = options; disabled.auto_match_enabled = false;
    Fixture f("<root", disabled); f.caret(5); f.ed->type(">"); CHECK(f.text() == "<root>"); f.ed->execute(C::Newline); CHECK(f.text() == "<root>\n    ");
    disabled = options; disabled.smart_indent = false;
    Fixture no_indent("<root></root>", disabled); no_indent.caret(6); no_indent.ed->execute(C::Newline); CHECK(no_indent.text() == "<root>\n</root>");
    disabled = options; disabled.auto_indent = false;
    Fixture no_auto("<root></root>", disabled); no_auto.caret(6); no_auto.ed->execute(C::Newline); CHECK(no_auto.text() == "<root>\n</root>");
    disabled = options; disabled.indent_brackets = false;
    Fixture no_expand("<root></root>", disabled); no_expand.caret(6); no_expand.ed->execute(C::Newline); CHECK(no_expand.text() == "<root>\n</root>");
    Fixture existing("<root</root>", options); existing.caret(5); existing.ed->type(">"); CHECK(existing.text() == "<root></root>");
}
TEST_CASE("controller: XML comments toggle selections and current lines atomically") {
    const EditorOptions options{.indent_syntax = IndentSyntax::Xml, .block_comment = {"<!--", "-->"}};
    Fixture f("  <root/>\n<child/>", options); f.ed->set_selections(SelectionSet(Selection::range(2, 9)));
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "  <!-- <root/> -->\n<child/>");
    REQUIRE(f.ed->execute(C::ToggleLineComment)); CHECK(f.text() == "  <root/>\n<child/>");
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "  <!-- <root/> -->\n<child/>");
    REQUIRE(f.ed->execute(C::Undo)); CHECK(f.text() == "  <root/>\n<child/>");
    Fixture lines("  <a/>\n  <b/>", options); lines.carets({2, 9}); REQUIRE(lines.ed->execute(C::ToggleLineComment));
    CHECK(lines.text() == "  <!-- <a/> -->\n  <!-- <b/> -->"); REQUIRE(lines.ed->execute(C::Undo)); CHECK(lines.text() == "  <a/>\n  <b/>");
    Fixture blank("  ", options); blank.caret(2); REQUIRE(blank.ed->execute(C::ToggleLineComment)); CHECK(blank.text() == "  <!--  -->");
    REQUIRE(blank.ed->execute(C::ToggleLineComment)); CHECK(blank.text() == "  ");
}
TEST_CASE("controller: XML invalid comment selections never partially apply") {
    const EditorOptions options{.indent_syntax = IndentSyntax::Xml, .block_comment = {"<!--", "-->"}};
    for (const auto source : {"<root a='value'/>", "<![CDATA[value]]>", "<root/><!-- existing -->", "a--b"}) {
        Fixture f(source, options);
        const auto start = f.text().find("value");
        if (start != std::string::npos) f.ed->set_selections(SelectionSet(Selection::range(start, start + 5)));
        else f.ed->execute(C::SelectAll);
        f.ed->execute(C::ToggleLineComment); CHECK(f.text() == source); CHECK_FALSE(f.doc->can_undo());
    }
    Fixture mixed("<ok/>\na--b", options); mixed.carets({0, 6}); mixed.ed->execute(C::ToggleLineComment);
    CHECK(mixed.text() == "<ok/>\na--b"); CHECK_FALSE(mixed.doc->can_undo());
}
#endif

TEST_CASE("controller: Home and End follow wrapped rows") {
    Fixture f("abcdefghijklmnopqrstuvwx\n  tail\n\n", {.word_wrap = true});
    f.ed->set_viewport(90, 200);  // Перенос после восьми графем.
    REQUIRE(f.ed->line_wrap(0).starts == std::vector<std::uint32_t>{0, 8, 16});

    SUBCASE("End includes the last character and stays on the same row") {
        f.caret(3);
        f.ed->execute(C::CursorEnd);
        CHECK(f.head() == 8);
        CHECK(f.ed->selections().primary().row_end);
        CHECK(f.ed->primary_caret_rect().x == doctest::Approx(80));
        CHECK(f.ed->primary_caret_rect().y == doctest::Approx(0));
        f.ed->execute(C::CursorEnd);
        CHECK(f.head() == 8);
        f.ed->execute(C::CursorHome);
        CHECK(f.head() == 0);
        f.caret(8);  // Та же позиция, но начало следующего ряда.
        f.ed->execute(C::CursorHome);
        CHECK(f.head() == 8);
        f.ed->execute(C::CursorEnd);
        CHECK(f.head() == 16);
        CHECK(f.ed->primary_caret_rect().y == doctest::Approx(20));
    }
    SUBCASE("Shift selects complete rows without crossing the wrap") {
        f.caret(3);
        f.ed->execute(C::SelectEnd);
        CHECK(f.ed->selections().primary() == Selection{3, 8, Selection::kNoGoal, true});
        f.ed->execute(C::Copy);
        CHECK(f.clipboard.text() == "defgh");
        f.ed->execute(C::SelectHome);
        CHECK(f.ed->selections().primary() == Selection::range(3, 0));
        f.caret(11);
        f.ed->execute(C::SelectHome);
        CHECK(f.ed->selections().primary() == Selection::range(11, 8));
        f.ed->execute(C::SelectEnd);
        CHECK(f.ed->selections().primary() == Selection{11, 16, Selection::kNoGoal, true});
    }
    SUBCASE("vertical movement and added cursors keep the end column") {
        f.caret(3);
        f.ed->execute(C::CursorEnd);
        f.ed->execute(C::CursorDown);
        CHECK(f.head() == 16);
        CHECK(f.ed->selections().primary().row_end);
        CHECK(f.ed->primary_caret_rect().y == doctest::Approx(20));
        f.ed->execute(C::CursorDown);
        CHECK(f.head() == 24);
        CHECK_FALSE(f.ed->selections().primary().row_end);
        f.ed->execute(C::CursorUp);
        CHECK(f.head() == 16);
        f.ed->execute(C::AddCursorAbove);
        CHECK(f.heads() == std::vector<std::size_t>{8, 16});
        CHECK(f.ed->selections().primary().row_end);
        CHECK(f.ed->primary_caret_rect().y == doctest::Approx(0));
        f.ed->execute(C::CursorHome);
        CHECK(f.heads() == std::vector<std::size_t>{0, 8});
        for (const auto& s : f.ed->selections()) CHECK(s.goal == Selection::kNoGoal);
    }
    SUBCASE("multicursors retain their anchors and primary selection") {
        f.ed->set_selections(
            SelectionSet({Selection::caret(3), Selection::caret(11), Selection::caret(20)}, 1));
        f.ed->execute(C::SelectEnd);
        REQUIRE(f.ed->selections().size() == 3);
        CHECK(f.ed->selections()[0] == Selection{3, 8, Selection::kNoGoal, true});
        CHECK(f.ed->selections()[1] == Selection{11, 16, Selection::kNoGoal, true});
        CHECK(f.ed->selections()[2] == Selection::range(20, 24));
        CHECK(f.ed->selections().primary_index() == 1);
        f.ed->execute(C::CursorHome);
        CHECK(f.heads() == std::vector<std::size_t>{0, 8, 16});
        CHECK(f.ed->selections().primary_index() == 1);
    }
    SUBCASE("typing and undo use the actual boundary position") {
        f.caret(3);
        f.ed->execute(C::SelectEnd);
        f.ed->type("X");
        CHECK(f.text() == "abcXijklmnopqrstuvwx\n  tail\n\n");
        f.ed->execute(C::Undo);
        CHECK(f.text() == "abcdefghijklmnopqrstuvwx\n  tail\n\n");
        CHECK(f.ed->selections().primary() == Selection{3, 8, Selection::kNoGoal, true});
        CHECK(f.ed->primary_caret_rect().y == doctest::Approx(0));
    }
    SUBCASE("horizontal and document movements discard the old row side") {
        f.caret(3);
        f.ed->execute(C::CursorEnd);
        f.ed->execute(C::CursorRight);
        CHECK(f.head() == 9);
        CHECK_FALSE(f.ed->selections().primary().row_end);
        f.ed->execute(C::CursorLeft);
        CHECK(f.head() == 8);
        CHECK(f.ed->primary_caret_rect().y == doctest::Approx(20));
        f.ed->execute(C::CursorDocumentEnd);
        CHECK(f.head() == f.doc->text().size());
        f.ed->execute(C::CursorDocumentStart);
        CHECK(f.head() == 0);
    }
    SUBCASE("rewrapping and disabling wrap recompute the boundary") {
        f.caret(3);
        f.ed->execute(C::CursorEnd);
        f.ed->set_viewport(170, 200);
        CHECK(f.ed->primary_caret_rect().x == doctest::Approx(80));
        CHECK(f.ed->primary_caret_rect().y == doctest::Approx(0));
        f.ed->execute(C::CursorEnd);
        CHECK(f.head() == 16);
        f.ed->execute(C::ToggleWordWrap);
        f.ed->execute(C::CursorEnd);
        CHECK(f.head() == 24);
        CHECK_FALSE(f.ed->selections().primary().row_end);
    }
    SUBCASE("external changes discard the old row side") {
        f.caret(3);
        f.ed->execute(C::CursorEnd);
        REQUIRE(f.doc->insert(0, "X"));
        CHECK(f.head() == 9);
        CHECK_FALSE(f.ed->selections().primary().row_end);
    }
    SUBCASE("short and empty lines keep logical line behavior") {
        f.caret(30);
        f.ed->execute(C::CursorHome);
        CHECK(f.head() == 27);
        f.ed->execute(C::CursorHome);
        CHECK(f.head() == 25);
        f.ed->execute(C::CursorEnd);
        CHECK(f.head() == 31);
        f.caret(32);
        f.ed->execute(C::CursorHome);
        f.ed->execute(C::CursorEnd);
        CHECK(f.head() == 32);
        CHECK_FALSE(f.ed->selections().primary().row_end);
    }
}

TEST_CASE("controller: wrapped Home keeps smart indentation in the first row") {
    Fixture f("  abc defghijklmnopqrstuvwxyz", {.word_wrap = true});
    f.ed->set_viewport(90, 200);
    REQUIRE(f.ed->line_wrap(0).starts[1] == 6);
    f.caret(4);
    f.ed->execute(C::CursorHome);
    CHECK(f.head() == 2);
    f.ed->execute(C::CursorHome);
    CHECK(f.head() == 0);
    f.caret(9);
    f.ed->execute(C::CursorHome);
    CHECK(f.head() == 6);
    CHECK(f.ed->primary_caret_rect().x == doctest::Approx(20));
    f.ed->execute(C::CursorHome);
    CHECK(f.head() == 6);
    CHECK_FALSE(f.doc->is_modified());
    CHECK_FALSE(f.doc->can_undo());
}

TEST_CASE("controller: wrapped row ends preserve graphemes and hanging spaces") {
    const std::string cluster = "👩🏽‍💻";
    std::string text;
    for (int i = 0; i < 12; ++i) text += cluster;
    Fixture f(text, {.word_wrap = true});
    f.ed->set_viewport(90, 200);
    f.caret(cluster.size() * 3);
    f.ed->execute(C::SelectEnd);
    CHECK(f.head() == cluster.size() * 8);
    CHECK(grapheme::is_boundary(f.doc->text(), f.head()));
    f.ed->execute(C::Copy);
    CHECK(f.clipboard.text() == text.substr(0, cluster.size() * 5));
    f.ed->execute(C::CursorHome);
    CHECK(f.head() == 0);

    Fixture spaces("abcdefg   next", {.word_wrap = true});
    spaces.ed->set_viewport(90, 200);
    spaces.caret(2);
    spaces.ed->execute(C::CursorEnd);
    CHECK(spaces.head() == 10);  // Висящие пробелы тоже входят в ряд.
    CHECK(spaces.ed->primary_caret_rect().y == doctest::Approx(0));
    spaces.ed->execute(C::CursorHome);
    CHECK(spaces.head() == 0);
}
