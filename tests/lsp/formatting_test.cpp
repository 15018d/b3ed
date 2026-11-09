// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include "core/utf8.hpp"
#include "lsp/workspace_edit.hpp"

using namespace b3ed;

namespace {
json::Value edit(const TextSnapshot& text, std::size_t start, std::size_t end,
                 std::string replacement, lsp::Encoding encoding = lsp::Encoding::kUtf16) {
    json::Object value;
    value.set("range", lsp::to_range(text, start, end, encoding));
    value.set("newText", std::move(replacement));
    return value;
}
}  // namespace

TEST_CASE("formatting: no-op edits leave text, cursor and undo history unchanged") {
    Document document("é😀\n");
    const auto plan = lsp::plan_formatting(
        json::Array{edit(document.text(), 0, document.text().size(), "é😀\r\n")}, document.text(),
        lsp::Encoding::kUtf16);
    REQUIRE(plan);
    CHECK(plan->empty());
    SelectionSet selections(Selection::caret(2));
    REQUIRE(apply_replacements(document, selections, *plan));
    CHECK(selections.primary().head == 2);
    CHECK(document.version() == 0);
    CHECK_FALSE(document.can_undo());
    REQUIRE(lsp::plan_formatting(json::Value(nullptr), document.text(), lsp::Encoding::kUtf16));
    CHECK(lsp::plan_formatting(json::Value(nullptr), document.text(), lsp::Encoding::kUtf16)
              ->empty());
}

TEST_CASE("formatting: trim full-document replacements and preserve unchanged cursor positions") {
    Document document("head\nx=1;\ntail\n");
    const auto plan = lsp::plan_formatting(
        json::Array{edit(document.text(), 0, document.text().size(), "head\nx = 1;\ntail\n")},
        document.text(), lsp::Encoding::kUtf16);
    REQUIRE(plan);
    REQUIRE(plan->size() == 1);
    CHECK(plan->front().range == TextRange{6, 7});
    CHECK(plan->front().text == " = ");
    SelectionSet selections(std::vector<Selection>{Selection::caret(0), Selection::caret(11)});
    REQUIRE(apply_replacements(document, selections, *plan));
    CHECK(document.text().text() == "head\nx = 1;\ntail\n");
    CHECK(selections[0].head == 0);
    CHECK(selections[1].head == 13);
    REQUIRE(document.undo());
    CHECK(document.text().text() == "head\nx=1;\ntail\n");
    CHECK_FALSE(document.can_undo());
}

TEST_CASE("formatting: trimming respects UTF-8 boundaries across piece tree chunks") {
    const std::vector<std::pair<std::string, std::string>> samples{
        {"é", "ê"},
        {"é", "ĩ"},
        {"😀", "😁"},
        {"aé", "abé"},
        {"éx", "x"},
        {"x", "éx"},
        {"é😀", "é😁"},
        {"a", ""},
        {"", "é"},
        {"same", "same"},
        {std::string(5000, 'a') + "é😀x=1" + std::string(5000, 'b'),
         std::string(5000, 'a') + "é😀x = 1" + std::string(5000, 'b')},
    };
    for (const auto& [before, after] : samples) {
        Document document(before);
        // Дробим дерево; результат не должен зависеть от расположения кусков.
        REQUIRE(document.insert(0, "prefix"));
        REQUIRE(document.erase(0, 6));
        const auto plan =
            lsp::plan_formatting(json::Array{edit(document.text(), 0, before.size(), after)},
                                 document.text(), lsp::Encoding::kUtf16);
        REQUIRE(plan);
        for (const auto& replacement : *plan) {
            CHECK(utf8::is_valid(document.text().substr(0, replacement.range.start)));
            CHECK(utf8::is_valid(document.text().substr(
                replacement.range.end, document.text().size() - replacement.range.end)));
            CHECK(utf8::is_valid(replacement.text));
        }
        SelectionSet selections;
        REQUIRE(apply_replacements(document, selections, *plan));
        CHECK(document.text().text() == after);
        CHECK(utf8::is_valid(document.text().text()));
    }
}

TEST_CASE("formatting: malformed and overlapping responses reject the whole plan before trimming") {
    const PieceTree text("abc");
    CHECK_FALSE(lsp::plan_formatting(json::Value(42), text, lsp::Encoding::kUtf16));
    json::Object missing;
    missing.set("range", lsp::to_range(text, 0, 1, lsp::Encoding::kUtf16));
    CHECK_FALSE(lsp::plan_formatting(json::Array{edit(text, 0, 1, "A"), missing}, text,
                                     lsp::Encoding::kUtf16));
    // Первая правка — no-op, но пересечение всё равно является ошибкой сервера.
    CHECK_FALSE(lsp::plan_formatting(json::Array{edit(text, 0, 3, "abc"), edit(text, 1, 2, "B")},
                                     text, lsp::Encoding::kUtf16));
    const PieceTree unicode("é😀");
    auto broken = json::parse(
        R"({"range":{"start":{"line":0,"character":2},"end":{"line":0,"character":3}},"newText":"X"})");
    REQUIRE(broken);
    CHECK_FALSE(lsp::plan_formatting(json::Array{*broken}, unicode, lsp::Encoding::kUtf16));
}
