// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "core/document.hpp"
#include "core/editing.hpp"
#include "core/find.hpp"
#include "core/search.hpp"

using namespace b3ed;

namespace {

std::vector<TextRange> all(const Document& d, const FindQuery& q, std::size_t limit = kNoLimit, bool* truncated = nullptr) {
    auto f = Finder::create(q);
    REQUIRE(f);
    auto r = f->find_all(d.text(), {0, d.text().size()}, limit, truncated);
    REQUIRE(r);
    return *r;
}

}  // namespace

TEST_CASE("find: plain, case, whole word, regex") {
    const Document d("Foo foo food\nFOO", LineEnding::LF);
    CHECK(all(d, {.pattern = "foo"}).size() == 4);  // по умолчанию без учёта регистра
    CHECK(all(d, {.pattern = "foo", .case_sensitive = true}) == std::vector<TextRange>{{4, 7}, {8, 11}});
    CHECK(all(d, {.pattern = "foo", .whole_word = true}).size() == 3);
    CHECK(all(d, {.pattern = "fo+d", .regex = true}) == std::vector<TextRange>{{8, 12}});
    CHECK(all(d, {.pattern = "^", .regex = true}).empty());  // пустые совпадения не показываются
    CHECK(all(d, {.pattern = ""}).empty());
    bool truncated = false;
    CHECK(all(d, {.pattern = "o"}, 3, &truncated).size() == 3);
    CHECK(truncated);
    CHECK_FALSE(Finder::create({.pattern = "(", .regex = true}));  // ошибка шаблона
}

TEST_CASE("find: next/previous wrap around") {
    const Document d("ab ab ab", LineEnding::LF);
    auto f = Finder::create({.pattern = "ab"});
    REQUIRE(f);
    CHECK(f->find_next(d.text(), 1, true)->value() == TextRange{3, 5});
    CHECK(f->find_next(d.text(), 7, false)->has_value() == false);
    CHECK(f->find_next(d.text(), 7, true)->value() == TextRange{0, 2});  // по кругу
    CHECK(f->find_prev(d.text(), 5, true)->value() == TextRange{3, 5});
    CHECK(f->find_prev(d.text(), 1, true)->value() == TextRange{6, 8});
}

TEST_CASE("find: replacement plans, regex groups") {
    const Document d("x=1, y=22", LineEnding::LF);
    auto f = Finder::create({.pattern = R"((\w)=(\d+))", .regex = true});
    REQUIRE(f);
    auto plan = f->plan_replace(d.text(), "$2:\\U$1", {0, d.text().size()});
    REQUIRE(plan);
    REQUIRE(plan->size() == 2);
    CHECK((*plan)[0].text == "1:X");
    CHECK((*plan)[1].text == "22:Y");
    auto plain = Finder::create({.pattern = "$1"});  // не regex: буквально
    REQUIRE(plain);
    CHECK(plain->plan_replace(d.text(), "z", {0, d.text().size()})->empty());
}

TEST_CASE("find: line hits for results lists") {
    const Document d("first\nsecond needle and needle\r\nthird", LineEnding::LF);
    const auto matches = all(d, {.pattern = "needle"});
    const auto hits = line_hits(d.text(), matches);
    REQUIRE(hits.size() == 2);
    CHECK(hits[0].line == 1);
    CHECK(hits[0].column == 7);
    CHECK(hits[0].match_end == TextPosition{1, 13});
    CHECK(hits[0].line_text == "second needle and needle");  // без \r\n
    CHECK(hits[1].column == 18);

    std::string long_line(5000, 'a');
    long_line.replace(4000, 3, "XYZ");
    const Document big(long_line, LineEnding::LF);
    const auto h = line_hits(big.text(), all(big, {.pattern = "xyz"}));
    REQUIRE(h.size() == 1);
    CHECK(h[0].line_text.size() <= 300);
    CHECK(h[0].line_text.substr(h[0].text_offset, 3) == "XYZ");
    CHECK(h[0].match_end == TextPosition{0, 4003});
}

TEST_CASE("find: line hit targets retain long matches beyond the preview") {
    const Document doc("before " + std::string(700, 'a') + " after", LineEnding::LF);
    const auto hits = line_hits(doc.text(), all(doc, {.pattern = "a{700}", .regex = true}));
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].line == 0);
    CHECK(hits[0].column == 7);
    CHECK(hits[0].match_end == TextPosition{0, 707});
    CHECK(hits[0].line_text.size() <= 300);
    CHECK(hits[0].length < 700);
    CHECK(hits[0].text_offset + hits[0].length <= hits[0].line_text.size());
}

TEST_CASE("find: line hit targets retain multiline matches and newline-only matches") {
    const Document doc("pré foo\n🙂bar after\n", LineEnding::LF);
    const auto hits = line_hits(doc.text(), all(doc, {.pattern = "foo\\n🙂bar", .regex = true}));
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].line == 0);
    CHECK(hits[0].column == 5);
    CHECK(hits[0].match_end == TextPosition{1, 7});
    CHECK(hits[0].line_text == "pré foo");
    CHECK(hits[0].length == 3);

    const auto newlines = line_hits(doc.text(), all(doc, {.pattern = "\\n", .regex = true}));
    REQUIRE(newlines.size() == 2);
    CHECK(newlines[0].column == 8);
    CHECK(newlines[0].match_end == TextPosition{1, 0});
    CHECK(newlines[0].length == 0);
    CHECK(newlines[1].match_end == TextPosition{2, 0});
}

TEST_CASE("find: line hit targets use full unicode byte positions in clipped previews") {
    std::string match;
    for (int i = 0; i < 100; ++i) match += "é🙂";
    const Document doc("first\npré " + match + " after", LineEnding::LF);
    const auto hits = line_hits(doc.text(), all(doc, {.pattern = match}));
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].line == 1);
    CHECK(hits[0].column == 5);
    CHECK(hits[0].match_end == TextPosition{1, 605});
    CHECK(hits[0].line_text.size() <= 300);
    CHECK(hits[0].length < match.size());
    CHECK(hits[0].text_offset + hits[0].length <= hits[0].line_text.size());
}

TEST_CASE("find: replacing a selected match moves the caret once and preserves undo selections") {
    Document doc("cat cat cat", LineEnding::LF);
    const auto finder = Finder::create({.pattern = "cat"});
    REQUIRE(finder);
    const SelectionSet before(Selection::range(0, 3));
    auto selections = before;
    const auto replaced = finder->replace_selected(doc, selections, "elephant");
    REQUIRE(replaced);
    CHECK(*replaced);
    CHECK(doc.text().text() == "elephant cat cat");
    CHECK(selections.primary() == Selection::caret(8));
    CHECK(finder->find_next(doc.text(), selections.primary().head, true)->value() == TextRange{9, 12});
    const auto after = selections;
    REQUIRE(editing::undo(doc, selections));
    CHECK(selections == before);
    CHECK(doc.text().text() == "cat cat cat");
    REQUIRE(editing::redo(doc, selections));
    CHECK(selections == after);
    CHECK(doc.text().text() == "elephant cat cat");
}

TEST_CASE("find: selected regex replacement retains right context and captures") {
    struct Example {
        std::string pattern;
        std::string text;
        std::string replacement;
        std::string expected;
    };
    const std::vector<Example> examples{
        {R"(foo(?=bar))", "foobar foobar", "X", "Xbar foobar"},
        {R"(foo(?=(bar)))", "foobar foobar", "$1", "barbar foobar"},
        {R"(foo(?!$))", "foo foo", "X", "X foo"},
        {R"((foo$)|(foo(?= )))", "foo foo", "$1-$2", "-foo foo"},
        {R"(foo(?=\nbar))", "foo\nbar", "X", "X\nbar"},
    };
    for (const auto& ex : examples) {
        INFO(ex.pattern);
        Document doc(ex.text, LineEnding::LF);
        const auto finder = Finder::create({.pattern = ex.pattern, .regex = true});
        REQUIRE(finder);
        SelectionSet selections(Selection::range(0, 3));
        const auto result = finder->replace_selected(doc, selections, ex.replacement);
        REQUIRE(result);
        CHECK(*result);
        CHECK(doc.text().text() == ex.expected);
    }
}

TEST_CASE("find: selected regex replacement retains left context and unicode bytes") {
    Document doc("préfoo préfoo", LineEnding::LF);
    const auto finder = Finder::create({.pattern = R"((?<=pré)foo)", .regex = true});
    REQUIRE(finder);
    SelectionSet selections(Selection::range(4, 7));
    const auto result = finder->replace_selected(doc, selections, "é🙂");
    REQUIRE(result);
    CHECK(*result);
    CHECK(doc.text().text() == "préé🙂 préfoo");
    CHECK(selections.primary() == Selection::caret(10));
    CHECK(finder->find_next(doc.text(), 10, true)->value() == TextRange{15, 18});
}

TEST_CASE("find: selected replacement leaves an unrelated selection and history unchanged") {
    Document doc("cat cat", LineEnding::LF);
    const auto finder = Finder::create({.pattern = "cat"});
    REQUIRE(finder);
    for (const auto selection : {Selection::caret(0), Selection::range(0, 2), Selection::range(0, 7),
                                 Selection::range(3, 6)}) {
        SelectionSet selections(selection);
        const auto result = finder->replace_selected(doc, selections, "X");
        REQUIRE(result);
        CHECK_FALSE(*result);
        CHECK(selections.primary() == selection);
        CHECK(doc.text().text() == "cat cat");
        CHECK_FALSE(doc.can_undo());
    }
}

TEST_CASE("find: selected replacement rejects read-only documents and invalid expansion atomically") {
    Document doc("cat cat", LineEnding::LF);
    const auto finder = Finder::create({.pattern = "(cat)", .regex = true});
    REQUIRE(finder);
    const SelectionSet before(Selection::range(0, 3));
    auto selections = before;
    doc.set_read_only(true);
    CHECK_FALSE(finder->replace_selected(doc, selections, "longer"));
    CHECK(selections == before);
    CHECK(doc.text().text() == "cat cat");
    CHECK_FALSE(doc.can_undo());
    doc.set_read_only(false);
    CHECK_FALSE(finder->replace_selected(doc, selections, "$99"));
    CHECK(selections == before);
    CHECK(doc.text().text() == "cat cat");
    CHECK_FALSE(doc.can_undo());
}

TEST_CASE("find: replacement deletion, reversed selection and other cursors use original coordinates") {
    Document doc("cat cat cat", LineEnding::LF);
    const auto finder = Finder::create({.pattern = "cat"});
    REQUIRE(finder);
    SelectionSet selections({Selection::range(3, 0), Selection::caret(11)});
    const auto result = finder->replace_selected(doc, selections, "");
    REQUIRE(result);
    CHECK(*result);
    CHECK(doc.text().text() == " cat cat");
    REQUIRE(selections.size() == 2);
    CHECK(selections[0] == Selection::caret(0));
    CHECK(selections[1] == Selection::caret(8));

    Document second("cat cat", LineEnding::LF);
    SelectionSet primary_last({Selection::caret(0), Selection::range(4, 7)}, 1);
    const auto last = finder->replace_selected(second, primary_last, "long");
    REQUIRE(last);
    CHECK(*last);
    CHECK(second.text().text() == "cat long");
    CHECK(primary_last.primary_index() == 1);
    CHECK(primary_last[0] == Selection::caret(0));
    CHECK(primary_last.primary() == Selection::caret(8));
}

TEST_CASE("find: previous preserves forward nonoverlap, full regex context and wrapping") {
    for (const bool regex : {false, true}) {
        const Document doc("aaaaa", LineEnding::LF);
        const auto finder = Finder::create({.pattern = "aa", .regex = regex}); REQUIRE(finder);
        CHECK(finder->find_prev(doc.text(), 5, false)->value() == TextRange{2, 4});
        CHECK(finder->find_prev(doc.text(), 3, false)->value() == TextRange{0, 2});
        CHECK_FALSE(finder->find_prev(doc.text(), 1, false)->has_value());
        CHECK(finder->find_prev(doc.text(), 0, true)->value() == TextRange{2, 4});
        CHECK(finder->find_prev(doc.text(), 100, false)->value() == TextRange{2, 4});
    }
    const Document doc("foobar foo", LineEnding::LF);
    const auto finder = Finder::create({.pattern = "foo(?=bar)|foo$", .regex = true}); REQUIRE(finder);
    CHECK(finder->find_prev(doc.text(), 3, false)->value() == TextRange{0, 3});
    CHECK(finder->find_prev(doc.text(), 0, true)->value() == TextRange{7, 10});
    const auto empty = Finder::create({.pattern = "^|$", .regex = true}); REQUIRE(empty);
    CHECK_FALSE(empty->find_prev(doc.text(), 0, true)->has_value());
}

TEST_CASE("find: cancellation stops scans with and without matches") {
    const Document doc(std::string(262144, 'a'), LineEnding::LF);
    std::stop_source cancellation; cancellation.request_stop();
    for (const bool regex : {false, true}) {
        for (const auto* pattern : {"a", "missing"}) {
            const auto finder = Finder::create({.pattern = pattern, .regex = regex}); REQUIRE(finder);
            CHECK_FALSE(finder->find_all(doc.text(), {0, doc.text().size()}, 10000, nullptr, cancellation.get_token()));
            CHECK_FALSE(finder->find_next(doc.text(), 0, true, cancellation.get_token()));
            CHECK_FALSE(finder->find_prev(doc.text(), doc.text().size(), true, cancellation.get_token()));
        }
    }
    std::stop_source during;
    std::size_t matches = 0;
    for_each_match(doc.text(), "a", {0, doc.text().size()}, {}, false, [&](TextRange) {
        ++matches; during.request_stop(); return true;
    }, during.get_token());
    CHECK(matches == 1);
    std::stop_source regex_stop;
    const auto regex = Regex::compile("a", {.cancellable = true}); REQUIRE(regex);
    const auto result = for_each_regex_match(doc.text(), *regex, {0, doc.text().size()}, [&](const RegexMatch&) {
        regex_stop.request_stop(); return true;
    }, 64, regex_stop.get_token());
    CHECK_FALSE(result);
}

TEST_CASE("find: block boundaries retain Unicode folding and matches spanning blocks") {
    std::string text(65535, '.'); text += "Я🙂suffix";
    const Document doc(text, LineEnding::LF);
    CHECK(all(doc, {.pattern = "я🙂SUFFIX"}) == std::vector<TextRange>{{65535, text.size()}});
    std::string pattern(70000, 'a');
    const Document long_needle("!" + pattern + "!", LineEnding::LF);
    CHECK(all(long_needle, {.pattern = pattern}) == std::vector<TextRange>{{1, 70001}});
}

TEST_CASE("replace: planners cancel without returning partial edits") {
    const Document doc("a a a", LineEnding::LF);
    std::stop_source cancellation;
    cancellation.request_stop();
    for (const bool regex : {false, true}) {
        const auto finder = Finder::create({.pattern = "a", .regex = regex});
        REQUIRE(finder);
        CHECK_FALSE(finder->plan_replace(doc.text(), "X", {0, doc.text().size()}, kNoLimit,
                                         cancellation.get_token()));
    }
    CHECK(doc.text().text() == "a a a");
    CHECK_FALSE(doc.can_undo());
}

TEST_CASE("replace: payload limits are exact and errors discard the entire plan") {
    const Document doc("a a", LineEnding::LF);
    for (const bool regex : {false, true}) {
        const auto finder = Finder::create({.pattern = "a", .regex = regex});
        REQUIRE(finder);
        const auto exact =
            finder->plan_replace(doc.text(), "XY", {0, doc.text().size()}, kNoLimit, {}, 4);
        REQUIRE(exact);
        CHECK(exact->size() == 2);
        CHECK_FALSE(
            finder->plan_replace(doc.text(), "XY", {0, doc.text().size()}, kNoLimit, {}, 3));
        const auto empty =
            finder->plan_replace(doc.text(), "", {0, doc.text().size()}, kNoLimit, {}, 0);
        REQUIRE(empty);
        CHECK(empty->size() == 2);
    }
    CHECK_FALSE(doc.can_undo());
}

TEST_CASE("replace: regex expansion checks the output budget before retry allocation") {
    const Document doc(std::string(9000, 'a'), LineEnding::LF);
    const auto finder = Finder::create({.pattern = "(a+)", .regex = true});
    REQUIRE(finder);
    CHECK_FALSE(
        finder->plan_replace(doc.text(), "$1$1", {0, doc.text().size()}, kNoLimit, {}, 17999));
    const auto exact =
        finder->plan_replace(doc.text(), "$1$1", {0, doc.text().size()}, kNoLimit, {}, 18000);
    REQUIRE(exact);
    REQUIRE(exact->size() == 1);
    CHECK(exact->front().text.size() == 18000);
    CHECK_FALSE(
        finder->plan_replace(doc.text(), "$9", {0, doc.text().size()}, kNoLimit, {}, 18000));
}

TEST_CASE("find: scoped regex retains real boundaries and context beyond the match") {
    const PieceTree text("xfooX foo\nrest");
    for (const auto& pattern : {"^foo", "foo$", "foo\\b", "foo.*X"}) {
        const auto finder = Finder::create({pattern, true}); REQUIRE(finder);
        const auto matches = finder->find_all(text, {1, 4}, 10); REQUIRE(matches); CHECK(matches->empty());
    }
    const auto finder = Finder::create({"(?<=x)foo(?=(X))", true}); REQUIRE(finder);
    const auto matches = finder->find_all(text, {1, 4}, 10); REQUIRE(matches); CHECK(*matches == std::vector<TextRange>{{1, 4}});
    const auto plan = finder->plan_replace(text, "$1", {1, 4}); REQUIRE(plan); REQUIRE(plan->size() == 1); CHECK(plan->front().text == "X");
    CHECK(finder->find_next(text, 0, true, {}, TextRange{1, 4}).value() == TextRange{1, 4});
    CHECK(finder->find_prev(text, 1, true, {}, TextRange{1, 4}).value() == TextRange{1, 4});
}

TEST_CASE("find: full regex context crosses iterator windows without enlarging the selected range") {
    const PieceTree text(std::string(60, ' ') + "foo" + std::string(300, 'x') + " tail");
    const auto regex = Regex::compile("foo(?=(x{300}))"); REQUIRE(regex);
    std::vector<TextRange> matches;
    const auto status = for_each_regex_match(text, *regex, {60, 63}, [&](const RegexMatch& match) {
        matches.push_back(match.range()); const auto expanded = match.expand("$1"); REQUIRE(expanded); CHECK(*expanded == std::string(300, 'x')); return true;
    }, 64, {}, true);
    REQUIRE(status); CHECK(matches == std::vector<TextRange>{{60, 63}});
}

TEST_CASE("find: scoped regex skips crossing matches without losing later matches inside the range") {
    const PieceTree text("foox");
    const auto finder = Finder::create({"foox|o", true}); REQUIRE(finder);
    const auto matches = finder->find_all(text, {0, 3}, 10); REQUIRE(matches);
    CHECK(*matches == std::vector<TextRange>{{1, 2}, {2, 3}});
    const auto plan = finder->plan_replace(text, "X", {0, 3}); REQUIRE(plan);
    REQUIRE(plan->size() == 2);
    CHECK(plan->front().range == TextRange{1, 2});
    CHECK(plan->back().range == TextRange{2, 3});
}
