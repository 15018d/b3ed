// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "core/document.hpp"
#include "core/find.hpp"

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
    CHECK(hits[0].line_text == "second needle and needle");  // без \r\n
    CHECK(hits[1].column == 18);

    std::string long_line(5000, 'a');
    long_line.replace(4000, 3, "XYZ");
    const Document big(long_line, LineEnding::LF);
    const auto h = line_hits(big.text(), all(big, {.pattern = "xyz"}));
    REQUIRE(h.size() == 1);
    CHECK(h[0].line_text.size() <= 300);
    CHECK(h[0].line_text.substr(h[0].text_offset, 3) == "XYZ");
}
