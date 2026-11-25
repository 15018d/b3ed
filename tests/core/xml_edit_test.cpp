// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "core/xml_edit.hpp"

#include <doctest/doctest.h>

#include <array>

#include "core/comments.hpp"
using namespace b3ed;
namespace {
std::optional<XmlInsertion> greater_for(std::string_view source) {
    XmlEdit xml;
    return xml.greater(PieceTree(source), source.size(), true, true);
}
SyntaxNewline xml_newline(std::string_view source, std::size_t pos, bool expand = true,
                          IndentStyle style = {}) {
    INFO(source);
    INFO(pos);
    XmlEdit xml;
    const auto plan = xml.newline(PieceTree(source), pos, style, expand);
    REQUIRE(plan);
    return *plan;
}
}  // namespace
TEST_CASE("XML editing: qualified and Unicode tag names close with attributes") {
    for (const auto source :
         {"<root", "<root ", "<root a='v'", "<root a=\"x > y\" b='v'", "<root\n    a='v'"}) {
        const auto plan = greater_for(source);
        REQUIRE(plan);
        CHECK(plan->text == "></root>");
        CHECK(plan->caret == 1);
    }
    for (const auto name : {"p:node", "узел", "日本語", "a\xCC\x81", "\xF0\x90\x80\x80", "_root"}) {
        const auto plan = greater_for("<" + std::string(name));
        REQUIRE(plan);
        CHECK(plan->text == "></" + std::string(name) + ">");
    }
    CHECK_FALSE(greater_for("<1bad"));
    CHECK_FALSE(greater_for("<\xC2\xB7"));
}
TEST_CASE(
    "XML editing: comments, CDATA, PI, declarations, values and self-closing tags stay literal") {
    for (const auto source :
         {"<!-- <fake", "<![CDATA[<fake", "<?xml version='1.0'", "<?pi <fake",
          "<!DOCTYPE root [<?pi ] > <fake", "<!DOCTYPE root", "<!DOCTYPE root [<!ELEMENT fake",
          "<!DOCTYPE root [<!-- > ] --> <!ENTITY fake '<fake'", "<root a='value", "<root a=",
          "<root bad", "<root/", "<root /", "<root/ ", "</root", "<root><wrong></root><new"})
        CHECK_MESSAGE(!greater_for(source), source);
    for (const auto prefix :
         {"<!-- <fake> -->", "<![CDATA[<fake>]]>", "<?pi <fake?>",
          "<!DOCTYPE root [<!-- ] > --> <!ENTITY name '<fake>'>]>",
          "<!DOCTYPE root SYSTEM 'fake>uri'>", "<!DOCTYPE root [<?pi ] > <fake?>]>"}) {
        const auto plan = greater_for(std::string(prefix) + "\n<root");
        REQUIRE(plan);
        CHECK(plan->text == "></root>");
    }
}
TEST_CASE("XML editing: existing matching closing tags are not duplicated") {
    for (const auto suffix : {"</root>", "text</root>", "\n<child/><root></root>\n</root>",
                              "<!-- </root> -->actual</root>"}) {
        XmlEdit xml;
        const PieceTree text("<root" + std::string(suffix));
        CHECK_FALSE(xml.greater(text, 5, true, true));
    }
    XmlEdit xml;
    const PieceTree missing("<parent><child</parent>");
    const auto plan = xml.greater(missing, 14, true, true);
    REQUIRE(plan);
    CHECK(plan->text == "></child>");
    CHECK_FALSE(greater_for("<" + std::string(XmlEdit::kMaxNameBytes + 1, 'x')));
}
TEST_CASE("XML editing: Enter expands matching tags and preserves literal contexts") {
    auto plan = xml_newline("  <p:root>   </p:root>", 10);
    CHECK(plan.indent == "      ");
    REQUIRE(plan.closing_indent);
    CHECK(*plan.closing_indent == "  ");
    CHECK(plan.trim_end == 13);
    plan = xml_newline("<root></root>", 6, false);
    CHECK(plan.indent.empty());
    CHECK_FALSE(plan.closing_indent);
    plan = xml_newline("<root></other>", 6);
    CHECK(plan.indent == "    ");
    CHECK_FALSE(plan.closing_indent);
    plan = xml_newline("\t<root>", 7, true, {.use_tabs = true});
    CHECK(plan.indent == "\t\t");
    plan = xml_newline("<root attr='v'", 14);
    CHECK(plan.indent == "    ");
    plan = xml_newline("<root>\n        manual", 21);
    CHECK(plan.indent == "        ");
    for (const auto source :
         {"<!--\n  <root>", "<![CDATA[\n  <root>", "<?pi\n  <root>", "<root attr='\n  value>"}) {
        plan = xml_newline(source, std::string_view(source).size());
        CHECK(plan.indent == "  ");
        CHECK_FALSE(plan.closing_indent);
    }
}
TEST_CASE("XML editing: closing tag alignment uses its matching opener") {
    const PieceTree text("  <root>\n        </root");
    XmlEdit xml;
    const auto plan = xml.greater(text, text.size(), false, true);
    REQUIRE(plan);
    CHECK(plan->start == 9);
    CHECK(plan->text == "  </root>");
    CHECK(plan->caret == 9);
    xml.begin_input();
    CHECK_FALSE(xml.greater(text, text.size(), false, false));
    const PieceTree inline_text("<root>text</root");
    xml.reset();
    CHECK_FALSE(xml.greater(inline_text, inline_text.size(), false, true));
}
TEST_CASE("XML editing: cache invalidates after earlier batch edits, undo and redo") {
    Document doc("<!--\n" + std::string(3000, 'x') + "\n-->\n<root");
    XmlEdit xml;
    auto connection =
        doc.on_change().connect([&](const DocumentChange& c) { xml.invalidate(c.changes); });
    auto check = [&] {
        xml.begin_input();
        XmlEdit fresh;
        const auto actual = xml.greater(doc.text(), doc.text().size(), true, true);
        const auto expected = fresh.greater(doc.text(), doc.text().size(), true, true);
        CHECK(actual.has_value() == expected.has_value());
        if (actual && expected) CHECK(actual->text == expected->text);
    };
    check();
    const std::vector<TextEdit> edits{{0, 0, "\n"}, {3006, 3, ""}};
    REQUIRE(doc.apply(edits));
    check();
    REQUIRE(doc.undo());
    check();
    REQUIRE(doc.redo());
    check();
}
TEST_CASE("XML editing: scan and nesting limits fall back safely and resume") {
    for (const auto& [prefix, suffix] : std::array{
             std::pair{"<!--", "-->"}, std::pair{"<![CDATA[", "]]>"}, std::pair{"<?pi ", "?>"}}) {
        const PieceTree text(std::string(prefix) + std::string(70000, ' ') + suffix + "\n<root");
        XmlEdit long_xml;
        CHECK_FALSE(long_xml.greater(text, text.size(), true, true));
        long_xml.begin_input();
        REQUIRE(long_xml.greater(text, text.size(), true, true));
    }
    const PieceTree large(std::string(10000, '\n') + std::string(60000, ' ') + "\n<root");
    XmlEdit xml;
    CHECK_FALSE(xml.greater(large, large.size(), true, true));
    xml.begin_input();
    REQUIRE(xml.greater(large, large.size(), true, true));
    std::string source;
    for (std::size_t i = 0; i <= XmlEdit::kMaxDepth; ++i) source += "<a>";
    source += "<b";
    xml.reset();
    CHECK_FALSE(xml.greater(PieceTree(source), source.size(), true, true));
    const PieceTree suffix("<root" + std::string(XmlEdit::kScanBudget, ' '));
    xml.reset();
    CHECK_FALSE(xml.greater(suffix, 5, true, true));
}
TEST_CASE("XML comments: wrapping, unwrapping, validation and overlapping selections") {
    const BlockComment delimiters{"<!--", "-->"};
    Document doc("  <root/>\n<child/>");
    SelectionSet selections(Selection::range(2, 9));
    auto plan = plan_toggle_block_comments(doc.text(), std::array{TextRange{2, 9}}, delimiters);
    REQUIRE(plan);
    REQUIRE(apply_replacements(doc, selections, *plan));
    CHECK(doc.text().text() == "  <!-- <root/> -->\n<child/>");
    plan = plan_toggle_block_comments(
        doc.text(), std::array{TextRange{selections.primary().start(), selections.primary().end()}},
        delimiters);
    REQUIRE(plan);
    REQUIRE(apply_replacements(doc, selections, *plan));
    CHECK(doc.text().text() == "  <root/>\n<child/>");
    for (const auto source : {"a--b", "<!-- first --> <child/>", "<!-- first --> <!-- second -->"})
        CHECK_FALSE(plan_toggle_block_comments(
            PieceTree(source), std::array{TextRange{0, std::string_view(source).size()}},
            delimiters));
    plan = plan_toggle_block_comments(PieceTree("abc"),
                                      std::array{TextRange{0, 2}, TextRange{1, 3}}, delimiters);
    REQUIRE(plan);
    CHECK(plan->size() == 2);
}
