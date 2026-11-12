// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>
#include "core/grapheme.hpp"
#include "core/utf8.hpp"

using namespace b3ed;
namespace {
std::vector<std::size_t> boundaries(std::string_view text) {
    grapheme::State state; std::vector<std::size_t> result;
    for (std::size_t p = 0; p < text.size();) {
        const auto cp = utf8::decode(text, p);
        if (state.boundary_before(cp.cp, cp.cp == utf8::kReplacement && cp.len == 1)) result.push_back(p);
        p += cp.len;
    }
    result.push_back(text.size()); return result;
}
void check_navigation(std::string_view text, const std::vector<std::size_t>& expected) {
    PieceTree tree;
    // Куски разрезают даже многобайтовые точки: соседние байты не обязаны лежать рядом.
    for (std::size_t i = text.size(); i > 0; --i) tree.insert(0, text.substr(i - 1, 1));
    CHECK(boundaries(text) == expected);
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto p = expected[i];
        CHECK(grapheme::next(text, p) == expected[std::min(i + 1, expected.size() - 1)]);
        CHECK(grapheme::next(tree, p) == grapheme::next(text, p));
        CHECK(grapheme::previous(text, p) == expected[i == 0 ? 0 : i - 1]);
        CHECK(grapheme::previous(tree, p) == grapheme::previous(text, p));
    }
    for (std::size_t p = 0; p <= text.size(); ++p) {
        const auto upper = std::upper_bound(expected.begin(), expected.end(), p);
        const auto lower = std::lower_bound(expected.begin(), expected.end(), p);
        CHECK(grapheme::is_boundary(text, p) == std::binary_search(expected.begin(), expected.end(), p));
        CHECK(grapheme::is_boundary(tree, p) == grapheme::is_boundary(text, p));
        CHECK(grapheme::floor(text, p) == *std::prev(upper));
        CHECK(grapheme::floor(tree, p) == grapheme::floor(text, p));
        CHECK(grapheme::ceil(text, p) == *lower);
        CHECK(grapheme::ceil(tree, p) == grapheme::ceil(text, p));
        CHECK(grapheme::next(text, p) == (upper == expected.end() ? text.size() : *upper));
        CHECK(grapheme::next(tree, p) == grapheme::next(text, p));
        CHECK(grapheme::previous(text, p) == (lower == expected.begin() ? 0 : *std::prev(lower)));
        CHECK(grapheme::previous(tree, p) == grapheme::previous(text, p));
        CHECK(grapheme::backward_range(tree, p) == TextRange{grapheme::previous(text, p), *lower});
        CHECK(grapheme::forward_range(tree, p) == TextRange{*std::prev(upper), grapheme::next(text, p)});
    }
}
}  // namespace
TEST_CASE("grapheme: official Unicode 18 extended cluster conformance in strings and fragmented snapshots") {
    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path() / "data/unicode/GraphemeBreakTest-18.0.0.txt";
    std::ifstream input(path); REQUIRE(input);
    std::string line; int cases = 0;
    while (std::getline(input, line)) {
        line.resize(line.find('#') == std::string::npos ? line.size() : line.find('#'));
        std::istringstream fields(line); std::string item, text; std::vector<std::size_t> expected;
        while (fields >> item) {
            if (item == "÷") expected.push_back(text.size());
            else if (item != "×") {
                std::uint32_t cp = 0; const auto parsed = std::from_chars(item.data(), item.data() + item.size(), cp, 16);
                REQUIRE(parsed.ec == std::errc{}); utf8::append(text, static_cast<char32_t>(cp));
            }
        }
        if (expected.empty()) continue;
        CAPTURE(cases); CAPTURE(line); check_navigation(text, expected); ++cases;
    }
    CHECK(cases == 853);
}
TEST_CASE("grapheme: malformed UTF-8 bytes stay separate from marks and valid replacement characters") {
    const std::string text = std::string("a\xFF") + "\xCC\x81" + "\x80" + "�\xCC\x81";
    check_navigation(text, {0, 1, 2, 4, 5, 10});
    check_navigation(std::string("\xED\xA0\x80\xE2\x82"), {0, 1, 2, 3, 4, 5});
}
TEST_CASE("grapheme: empty text and offsets beyond the document clamp without reading bytes") {
    const PieceTree empty;
    CHECK(grapheme::next(empty, 99) == 0); CHECK(grapheme::previous(empty, 99) == 0);
    CHECK(grapheme::floor(empty, 99) == 0); CHECK(grapheme::ceil(empty, 99) == 0);
    CHECK(grapheme::is_boundary(empty, 0)); CHECK_FALSE(grapheme::is_boundary(empty, 99));
}
TEST_CASE("grapheme: random text including malformed bytes has consistent forward and reverse boundaries") {
    std::uint32_t random = 42;
    const std::vector<std::string> alphabet{"a", "\r", "\n", "\t", "\xFF", "\x80", "é", "👩", "🏽", "‍", "🇦", "🇧", "क", "्", "ᄀ", "ᅡ", "ᆨ", "؀", " "};
    for (int round = 0; round < 150; ++round) {
        std::string text;
        for (int i = 0; i < 20; ++i) { random = random * 1664525U + 1013904223U; text += alphabet[random % alphabet.size()]; }
        CAPTURE(round); check_navigation(text, boundaries(text));
    }
}
TEST_CASE("grapheme: long combining sequences and regional runs have no artificial context cutoff") {
    std::string cluster = "e"; for (int i = 0; i < 10000; ++i) cluster += "́";
    const std::string text = cluster + "Z";
    CHECK(grapheme::next(text, 0) == cluster.size()); CHECK(grapheme::previous(text, cluster.size()) == 0);
    CHECK(grapheme::floor(text, 500) == 0); CHECK(grapheme::ceil(text, 500) == cluster.size());
    std::string flags; for (int i = 0; i < 1001; ++i) flags += "🇦";
    CHECK(grapheme::previous(flags, 4004) == 4000); CHECK(grapheme::previous(flags, 4000) == 3992);
    CHECK(grapheme::next(flags, 3992) == 4000); CHECK(grapheme::next(flags, 3996) == 4000);
    CHECK(grapheme::floor(flags, 3996) == 3992); CHECK(grapheme::ceil(flags, 3996) == 4000);
}
