// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <random>
#include <string>
#include <vector>

#include "core/regex.hpp"
#include "core/replace.hpp"

using namespace b3ed;

namespace {

Regex re(std::string_view pattern, const RegexOptions& opts = {}) {
    auto r = Regex::compile(pattern, opts);
    REQUIRE_MESSAGE(r, (r ? "" : r.error().message));
    return std::move(*r);
}

std::vector<TextRange> all(const TextSnapshot& t, const Regex& rx, std::size_t window = 1u << 20,
                           TextRange range = {0, std::string::npos}) {
    std::vector<TextRange> out;
    const Status st = for_each_regex_match(t, rx, range, [&](const RegexMatch& m) {
        out.push_back(m.range());
        return true;
    }, window);
    REQUIRE(st);
    return out;
}

std::vector<std::string> texts(const TextSnapshot& t, const std::vector<TextRange>& ms) {
    std::vector<std::string> out;
    for (const TextRange& m : ms) out.push_back(t.substr(m.start, m.length()));
    return out;
}

// Документ из мелких кусков (иногда посреди UTF-8 символа).
PieceTree fragmented(const std::string& text, std::mt19937& rng) {
    PieceTree t;
    for (std::size_t pos = 0; pos < text.size();) {
        const std::size_t n = std::min<std::size_t>(1 + rng() % 7, text.size() - pos);
        t.insert(t.size(), text.substr(pos, n));
        t.insert(0, "#");
        t.erase(0, 1);
        pos += n;
    }
    return t;
}

}  // namespace

TEST_CASE("regex: compile errors are reported with position") {
    auto bad = Regex::compile("ab(c");
    REQUIRE_FALSE(bad);
    CHECK(bad.error().message.find("position 4") != std::string::npos);
    CHECK_FALSE(Regex::compile("[z-a]"));
    CHECK(Regex::compile("(?<year>\\d{4})").value().capture_count() == 1);
}

TEST_CASE("regex: editor semantics") {
    const PieceTree t("foo = 1\nbar = 22\n  baz = 333");
    CHECK(texts(t, all(t, re("\\d+"))) == std::vector<std::string>{"1", "22", "333"});
    CHECK(texts(t, all(t, re("^\\w+"))) == std::vector<std::string>{"foo", "bar"});  // ^ — начало строки
    CHECK(texts(t, all(t, re("\\d$"))) == std::vector<std::string>{"1", "2", "3"});
    CHECK(all(t, re("o.b")).empty());                                     // '.' не ловит '\n'
    CHECK(all(t, re("1.b", {.dot_all = true})).size() == 1);

    SUBCASE("unicode classes and caseless cyrillic") {
        const PieceTree u("Привет, МИР! мир_2 Ёлка");
        CHECK(texts(u, all(u, re("\\w+"))) == std::vector<std::string>{"Привет", "МИР", "мир_2", "Ёлка"});
        CHECK(all(u, re("мир", {.case_sensitive = false})).size() == 2);
        CHECK(all(u, re("ёлка", {.case_sensitive = false})).size() == 1);
        CHECK(all(u, re("мир", {.whole_word = true})).empty());  // «мир_2» — не целое слово
    }
    SUBCASE("invalid UTF-8 is tolerated") {
        const PieceTree bin("ok\xFF\xFEok");
        CHECK(all(bin, re("ok")).size() == 2);
        CHECK(all(bin, re("k.o")).empty());  // невалидные байты ни с чем не совпадают
    }
    SUBCASE("empty matches: one per line start, no duplicates") {
        CHECK(all(t, re("^")).size() == 3);
        CHECK(all(t, re("$")).size() == 3);
        const PieceTree e("");
        CHECK(all(e, re("^")).size() == 1);
        CHECK(all(e, re("x")).empty());
    }
}

TEST_CASE("regex: context before the search start is visible") {
    const PieceTree t("xfoo foo");
    const Regex rx = re("\\bfoo");
    auto next = regex_find_next(t, rx, 1);  // с середины "xfoo": \b слева не выполняется
    REQUIRE(next);
    REQUIRE(next->has_value());
    CHECK(**next == TextRange{5, 8});

    const Regex lb = re("(?<=x)foo");
    auto r = regex_find_next(t, lb, 1);
    REQUIRE(r);
    REQUIRE(r->has_value());
    CHECK(**r == TextRange{1, 4});
}

TEST_CASE("regex: windows are seamless (randomized vs a single window)") {
    std::mt19937 rng(31337);
    const std::string pieces[] = {"a", "b", "ab", " ", "\n", "Я", "1", "x9"};
    const char* patterns[] = {"a+",        "ab|b",      "\\w+",       "^.*$",   "\\d+$",
                              "(?<=a)b+",  "\\bab\\b",  "[^\\n]{3,}", "^",      "b*",
                              "(a)(b)?\\1", "Я+\\s*a",  "(?s)a.{0,6}b"};
    for (int round = 0; round < 25; ++round) {
        std::string text;
        const int len = 200 + static_cast<int>(rng() % 400);
        for (int i = 0; i < len; ++i) text += pieces[rng() % std::size(pieces)];
        const PieceTree t = fragmented(text, rng);
        for (const char* p : patterns) {
            const std::string pattern = p;
            CAPTURE(pattern);
            const Regex rx = re(p);
            const auto reference = all(t, rx, 1u << 30);  // одно окно на весь текст
            for (std::size_t window : {64u, 97u, 256u})
                REQUIRE(all(t, rx, window) == reference);
        }
    }
}

TEST_CASE("regex: a long greedy match spanning many windows") {
    std::string text = "go ";
    text += std::string(5000, 'a');
    text += " end";
    const PieceTree t(text);
    const auto ms = all(t, re("a+"), 64);
    REQUIRE(ms.size() == 1);
    CHECK(ms[0].length() == 5000);
}

TEST_CASE("regex: range limits") {
    const PieceTree t("aa bb aa bb");
    const auto in = all(t, re("\\w+$"), 1u << 20, {3, 5});  // конец диапазона — граница субъекта
    REQUIRE(in.size() == 1);
    CHECK(in[0] == TextRange{3, 5});
    CHECK(all(t, re("aa"), 1u << 20, {1, 11}).size() == 1);
}

TEST_CASE("regex: find previous") {
    const PieceTree t("one 1\ntwo 22\nthree 333");
    const Regex rx = re("\\d+");
    auto r = regex_find_prev(t, rx, t.size());
    REQUIRE(r);
    REQUIRE(r->has_value());
    CHECK(**r == TextRange{19, 22});
    r = regex_find_prev(t, rx, 19);
    REQUIRE(r->has_value());
    CHECK(**r == TextRange{10, 12});
    r = regex_find_prev(t, rx, 4);
    CHECK_FALSE(r->has_value());
}

TEST_CASE("regex: catastrophic backtracking fails instead of hanging") {
    const PieceTree t(std::string(40, 'a') + "b");
    const Regex rx = re("(a+)+$");
    const Status st = for_each_regex_match(t, rx, {0, t.size()}, [](const RegexMatch&) { return true; });
    CHECK_FALSE(st);
}

TEST_CASE("regex: groups and replacement templates") {
    const PieceTree t("2026-11-08 и 1999-01-31");
    const Regex rx = re("(?<y>\\d{4})-(\\d\\d)-(\\d\\d)");
    std::vector<std::string> out;
    REQUIRE(for_each_regex_match(t, rx, {0, t.size()}, [&](const RegexMatch& m) {
        CHECK(m.group_text(1).size() == 4);
        CHECK_FALSE(m.group(9).has_value());
        auto e = m.expand("$3.$2.${y}");
        REQUIRE(e);
        out.push_back(*e);
        return true;
    }));
    CHECK(out == std::vector<std::string>{"08.11.2026", "31.01.1999"});

    REQUIRE(for_each_regex_match(t, re("\\w+"), {0, t.size()}, [&](const RegexMatch& m) {
        auto upper = m.expand("\\U$0\\E!");
        REQUIRE(upper);
        CHECK(*upper == "2026!");
        auto bad = m.expand("$9");  // нет такой группы
        CHECK_FALSE(bad);
        return false;
    }));
}

TEST_CASE("replace: plan and apply as a single undo step") {
    Document doc("let a = 1;\nlet b = 22;\n", LineEnding::LF);
    SelectionSet sels(Selection::caret(doc.text().size()));

    auto plan = plan_regex_replace(doc.text(), re("let (\\w+) = (\\d+);"), "const $1 = $2 * 2;",
                                   {0, doc.text().size()});
    REQUIRE(plan);
    REQUIRE(plan->size() == 2);
    REQUIRE(apply_replacements(doc, sels, *plan));
    CHECK(doc.text().text() == "const a = 1 * 2;\nconst b = 22 * 2;\n");
    CHECK(sels.primary() == Selection::caret(doc.text().size()));  // курсор перенесён

    REQUIRE(doc.undo());
    CHECK(doc.text().text() == "let a = 1;\nlet b = 22;\n");

    const auto plain = plan_replace(doc.text(), "LET", "var", {.case_sensitive = false},
                                    {0, doc.text().size()}, 1);
    REQUIRE(plain);
    REQUIRE(plain->size() == 1);
    CHECK((*plain)[0] == TextReplacement{{0, 3}, "var"});

    auto bad = plan_regex_replace(doc.text(), re("let"), "$7", {0, doc.text().size()});
    CHECK_FALSE(bad);
    SelectionSet s2;
    CHECK(apply_replacements(doc, s2, {}));  // пустой план — no-op
}

TEST_CASE("regex: search in a plain string") {
    auto rx = Regex::compile("^[A-Z][A-Z\\d_]+$");
    REQUIRE(rx);
    CHECK(rx->search("MAX_SIZE"));
    CHECK_FALSE(rx->search("MaxSize"));
    auto ci = Regex::compile("привет", RegexOptions{.case_sensitive = false});
    REQUIRE(ci);
    CHECK(ci->search("Скажи ПРИВЕТ миру"));
}
