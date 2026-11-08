// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <random>
#include <string>
#include <vector>

#include "core/case_fold.hpp"
#include "core/search.hpp"
#include "core/utf8.hpp"

using namespace b3ed;

namespace {

// Документ из множества мелких вставок (иногда посреди UTF-8 символа): совпадения
// обязательно попадают на стыки кусков.
PieceTree fragmented(const std::string& text, std::mt19937& rng) {
    PieceTree t;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t n = std::min<std::size_t>(1 + rng() % 5, text.size() - pos);
        t.insert(t.size(), text.substr(pos, n));
        pos += n;
        // Ломаем «удлинение хвоста» (иначе соседние вставки слились бы в один кусок):
        // правка в начале сдвигает хвост хранилища, и следующая вставка — новый кусок.
        t.insert(0, "#");
        t.erase(0, 1);
    }
    return t;
}

std::vector<TextRange> naive_all(const std::string& hay, const std::string& needle, bool overlapping) {
    std::vector<TextRange> out;
    if (needle.empty()) return out;
    for (std::size_t p = hay.find(needle); p != std::string::npos;
         p = hay.find(needle, p + (overlapping ? 1 : needle.size())))
        out.push_back({p, p + needle.size()});
    return out;
}

}  // namespace

TEST_CASE("case_fold: preserves UTF-8 length for every code point") {
    for (char32_t cp = 0; cp < 0x30000; ++cp) {
        if (cp >= 0xD800 && cp <= 0xDFFF) continue;
        std::string a;
        utf8::append(a, cp);
        std::string b;
        utf8::append(b, simple_fold(cp));
        REQUIRE(a.size() == b.size());
    }
}

TEST_CASE("case_fold: common alphabets") {
    CHECK(folded("Hello WORLD") == "hello world");
    CHECK(folded("ПРИВЕТ Мир Ёж") == "привет мир ёж");
    CHECK(folded("ÀÉÎÕÜ Ÿ") == "àéîõü ÿ");
    CHECK(folded("ΑΒΓ Ώ") == "αβγ ώ");
    CHECK(folded("ĀĂ ĹĽ") == "āă ĺľ");
    CHECK(folded("İı") == "İı");     // турецкие i — без простой пары, не трогаем
    CHECK(folded("a\xFF" "B") == "a\xFF" "b");  // невалидные байты остаются
}

TEST_CASE("search: basic find_next / find_prev / find_all") {
    const PieceTree t("foo bar foo baz foofoo");
    CHECK(find_next(t, "foo", 0) == TextRange{0, 3});
    CHECK(find_next(t, "foo", 1) == TextRange{8, 11});
    CHECK(find_next(t, "qux", 0) == std::nullopt);
    CHECK(find_next(t, "", 0) == std::nullopt);
    CHECK(find_prev(t, "foo", t.size()) == TextRange{19, 22});
    CHECK(find_prev(t, "foo", 19) == TextRange{16, 19});
    CHECK(find_prev(t, "foo", 2) == std::nullopt);
    CHECK(find_all(t, "foo").size() == 4);
    CHECK(find_all(t, "foo", {}, 2).size() == 2);

    SUBCASE("whole word") {
        const SearchOptions ww{.case_sensitive = true, .whole_word = true};
        const auto all = find_all(t, "foo", ww);
        REQUIRE(all.size() == 2);
        CHECK(all[1] == TextRange{8, 11});
        const PieceTree u("слово словом слово_x слово");
        CHECK(find_all(u, "слово", ww).size() == 2);  // кириллица — тоже буквы слова
    }
    SUBCASE("case insensitive") {
        const PieceTree u("Ошибка ОШИБКА ошибка Error ERROR");
        const SearchOptions ci{.case_sensitive = false};
        CHECK(find_all(u, "ошибка", ci).size() == 3);
        CHECK(find_all(u, "eRRor", ci).size() == 2);
        CHECK(find_all(u, "ошибка").size() == 1);
    }
    SUBCASE("overlapping enumeration and prev picks the last start") {
        const PieceTree u("aaaa");
        CHECK(find_all(u, "aa").size() == 2);
        CHECK(find_prev(u, "aa", 4) == TextRange{2, 4});
        int count = 0;
        for_each_match(u, "aa", {0, 4}, {}, true, [&](TextRange) { return ++count > 0; });
        CHECK(count == 3);
    }
    SUBCASE("range limits") {
        int count = 0;
        for_each_match(t, "foo", {1, 11}, {}, false, [&](TextRange m) {
            CHECK(m == TextRange{8, 11});
            ++count;
            return true;
        });
        CHECK(count == 1);
    }
}

TEST_CASE("search: matches across piece boundaries (randomized)") {
    std::mt19937 rng(99);
    const std::string alphabet[] = {"a", "b", "Я", "я", "\n", "ab"};
    for (int round = 0; round < 60; ++round) {
        std::string text;
        const int len = static_cast<int>(rng() % 300);
        for (int i = 0; i < len; ++i) text += alphabet[rng() % std::size(alphabet)];
        const PieceTree t = fragmented(text, rng);
        REQUIRE(t.text() == text);
        if (text.size() > 5) REQUIRE(t.piece_count() > 1);

        for (int q = 0; q < 10; ++q) {
            std::string needle;
            const int nlen = 1 + static_cast<int>(rng() % 4);
            for (int i = 0; i < nlen; ++i) needle += alphabet[rng() % std::size(alphabet)];

            const auto expected = naive_all(text, needle, false);
            REQUIRE(find_all(t, needle) == expected);

            // Регистронезависимо: эталон — поиск в свёрнутом тексте.
            REQUIRE(find_all(t, needle, {.case_sensitive = false}) ==
                    naive_all(folded(text), folded(needle), false));

            const std::size_t from = text.empty() ? 0 : rng() % (text.size() + 1);
            const std::size_t p = text.find(needle, from);
            const auto next = find_next(t, needle, from);
            REQUIRE(next.has_value() == (p != std::string::npos));
            if (next) REQUIRE(next->start == p);

            const std::size_t before = text.empty() ? 0 : rng() % (text.size() + 1);
            const std::size_t rp = before >= needle.size() ? text.rfind(needle, before - needle.size())
                                                           : std::string::npos;
            const auto prev = find_prev(t, needle, before);
            REQUIRE(prev.has_value() == (rp != std::string::npos));
            if (prev) REQUIRE(prev->start == rp);
        }
    }
}

TEST_CASE("search: find_prev far from the match in a large document") {
    std::string big(1 << 20, 'x');
    big.replace(10, 6, "needle");
    const PieceTree t(big);
    CHECK(find_prev(t, "needle", t.size()) == TextRange{10, 16});
    CHECK(find_prev(t, "needle", 15) == std::nullopt);
}
