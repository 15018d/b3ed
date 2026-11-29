// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <algorithm>
#include <random>
#include <ranges>
#include <string>
#include <thread>
#include <vector>

#include "core/piece_tree.hpp"

using namespace b3ed;

namespace {

// Эталонная реализация line-запросов поверх std::string.
std::vector<std::size_t> ref_line_starts(const std::string& s) {
    std::vector<std::size_t> starts{0};
    for (std::size_t i = 0; i < s.size(); ++i)
        if (s[i] == '\n') starts.push_back(i + 1);
    return starts;
}

void check_equal(const TextSnapshot& t, const std::string& ref) {
    REQUIRE(t.size() == ref.size());
    REQUIRE(t.text() == ref);
    const auto starts = ref_line_starts(ref);
    REQUIRE(t.line_count() == starts.size());
    for (std::size_t i = 0; i < starts.size(); ++i) {
        REQUIRE(t.line_start(i) == starts[i]);
        const std::size_t end = i + 1 < starts.size() ? starts[i + 1] - 1 : ref.size();
        REQUIRE(t.line_end(i) == end);
        REQUIRE(t.line(i) == ref.substr(starts[i], end - starts[i]));
    }
    for (std::size_t off = 0; off <= ref.size(); ++off) {
        const auto it = std::upper_bound(starts.begin(), starts.end(), off);
        REQUIRE(t.line_of_offset(off) == static_cast<std::size_t>(it - starts.begin() - 1));
    }
}

std::string random_text(std::mt19937& rng, std::size_t max_len) {
    static constexpr char kAlphabet[] = "abc \n\r\xD0\xAF";
    std::uniform_int_distribution<std::size_t> len_d(0, max_len);
    std::uniform_int_distribution<std::size_t> ch_d(0, sizeof(kAlphabet) - 2);
    std::string s(len_d(rng), ' ');
    for (char& c : s) c = kAlphabet[ch_d(rng)];
    return s;
}

}  // namespace

TEST_CASE("piece_tree: empty") {
    PieceTree t;
    CHECK(t.size() == 0);
    CHECK(t.line_count() == 1);
    CHECK(t.line(0).empty());
    CHECK(t.line_start(5) == 0);
    CHECK(t.line_of_offset(0) == 0);
    t.erase(0, 10);
    CHECK(t.empty());
}

TEST_CASE("piece_tree: line positions retain metadata across long lines and edited snapshots") {
    const std::string initial = std::string(4096, 'a') + "\n" + std::string(4096, 'b') + "\n";
    std::string expected = initial;
    PieceTree tree(expected);
    const auto original = tree.snapshot();
    const auto check_positions = [](const TextSnapshot& snapshot, std::string_view bytes) {
        for (const std::size_t offset : {
                 std::size_t{0},
                 std::size_t{2047},
                 std::size_t{2048},
                 std::size_t{4095},
                 std::size_t{4096},
                 std::size_t{4097},
                 bytes.size(),
                 bytes.size() + 1,
             }) {
            const auto end = std::min(offset, bytes.size());
            const auto lines = std::ranges::count(bytes.substr(0, end), '\n');
            CHECK(snapshot.line_of_offset(offset) == static_cast<std::size_t>(lines));
        }
    };
    check_positions(original, expected);
    tree.insert(2048, "\n");
    expected.insert(2048, "\n");
    check_positions(tree.snapshot(), expected);
    check_positions(original, initial);
    tree.erase(2048, 1);
    expected.erase(2048, 1);
    check_positions(tree.snapshot(), expected);
    check_positions(original, initial);
}

TEST_CASE("piece_tree: basic edits and lines") {
    PieceTree t("hello\nworld");
    check_equal(t, "hello\nworld");

    t.insert(5, ", dear");
    check_equal(t, "hello, dear\nworld");

    t.insert(t.size(), "\n");
    check_equal(t, "hello, dear\nworld\n");
    CHECK(t.line_count() == 3);
    CHECK(t.line(2).empty());

    t.erase(5, 6);
    check_equal(t, "hello\nworld\n");

    t.replace(0, 5, "bye");
    check_equal(t, "bye\nworld\n");
    CHECK(t.at(4) == 'w');
}

TEST_CASE("piece_tree: typing coalesces into few pieces") {
    PieceTree t;
    for (int i = 0; i < 10000; ++i) t.insert(t.size(), "x");
    CHECK(t.size() == 10000);
    CHECK(t.piece_count() <= 10);  // куски ограничены по длине, но не по символу на кусок

    // Набор в середине документа тоже не плодит кусков.
    PieceTree u("aaaa\nbbbb");
    const std::size_t pos = 4;
    for (std::size_t i = 0; i < 100; ++i) u.insert(pos + i, "y");
    CHECK(u.piece_count() == 3);  // "aaaa" + "yyy…" + "\nbbbb"
}

TEST_CASE("piece_tree: large text is split into bounded pieces") {
    std::string big;
    for (int i = 0; i < 50000; ++i) big += "line " + std::to_string(i) + "\n";
    PieceTree t(big);
    CHECK(t.piece_count() > 1);
    CHECK(t.text() == big);
    CHECK(t.line_count() == 50001);
    CHECK(t.line(12345) == "line 12345");
    CHECK(t.line_of_offset(t.line_start(40000) + 3) == 40000);

    t.insert(1000, big);  // большая вставка тоже режется на куски
    CHECK(t.size() == big.size() * 2);
    CHECK(t.line_count() == 100001);
}

TEST_CASE("piece_tree: randomized against std::string") {
    std::mt19937 rng(12345);
    for (int round = 0; round < 30; ++round) {
        std::string ref = random_text(rng, 50);
        PieceTree t(ref);
        for (int step = 0; step < 200; ++step) {
            std::uniform_int_distribution<std::size_t> pos_d(0, ref.size());
            const std::size_t pos = pos_d(rng);
            if (rng() % 3 != 0) {
                const std::string s = random_text(rng, 8);
                t.insert(pos, s);
                ref.insert(pos, s);
            } else {
                const std::size_t len = rng() % 10;
                t.erase(pos, len);
                ref.erase(pos, std::min(len, ref.size() - pos));
            }
            REQUIRE(t.text() == ref);
        }
        check_equal(t, ref);
        const std::size_t a = rng() % (ref.size() + 1);
        CHECK(t.substr(a, 7) == ref.substr(a, 7));
    }
}

TEST_CASE("piece_tree: snapshots are isolated and restorable") {
    PieceTree t("abc\ndef");
    const TextSnapshot s1 = t.snapshot();
    t.insert(3, "XYZ");
    t.erase(0, 1);
    const TextSnapshot s2 = t.snapshot();
    t.insert(t.size(), "!!!");

    CHECK(s1.text() == "abc\ndef");
    CHECK(s2.text() == "bcXYZ\ndef");
    CHECK(t.text() == "bcXYZ\ndef!!!");

    t.restore(s1);
    CHECK(t.text() == "abc\ndef");
    t.insert(t.size(), "?");  // после restore правки продолжают работать
    CHECK(t.text() == "abc\ndef?");
    CHECK(s2.text() == "bcXYZ\ndef");
}

TEST_CASE("piece_tree: snapshot readable from another thread during edits") {
    PieceTree t;
    for (int i = 0; i < 2000; ++i) t.insert(t.size(), "0123456789\n");
    const TextSnapshot snap = t.snapshot();
    const std::string expected = snap.text();

    std::thread reader([&] {
        for (int i = 0; i < 50; ++i) {
            CHECK(snap.text() == expected);
            CHECK(snap.line_count() == 2001);
        }
    });
    for (int i = 0; i < 5000; ++i) t.insert(static_cast<std::size_t>(i * 7) % t.size(), "ab\n");
    reader.join();
    CHECK(t.line_count() == 7001);
}

TEST_CASE("piece_tree: for_each_chunk can stop early") {
    std::string big(200 * 1024, 'q');
    PieceTree t(big);
    int calls = 0;
    t.for_each_chunk(0, big.size(), [&](std::string_view) { return ++calls < 2; });
    CHECK(calls == 2);
}

TEST_CASE("piece_tree: adopt takes ownership without copying") {
    std::string big(100 * 1024, 'z');
    big[5000] = '\n';
    const char* original = big.data();
    PieceTree t = PieceTree::adopt(std::move(big));
    CHECK(t.size() == 100 * 1024);
    CHECK(t.line_count() == 2);
    std::string_view first;
    t.for_each_chunk(0, 1, [&](std::string_view c) { first = c; return false; });
    CHECK(first.data() == original);  // тот же буфер

    t.insert(t.size(), "tail");  // правки поверх принятого буфера работают
    t.insert(0, "head");
    CHECK(t.substr(0, 5) == "headz");
    CHECK(t.substr(t.size() - 5, 5) == "ztail");

    PieceTree small = PieceTree::adopt(std::string("hi\nyo"));  // SSO-строка
    CHECK(small.line(1) == "yo");
    CHECK(PieceTree::adopt(std::string()).empty());
}

TEST_CASE("piece_tree: batched apply matches sequential edits (all strategies)") {
    // Маленькие тексты: точечный путь (2 правки) и пересборка с уплотнением (сотни правок).
    // Большие тексты: пересборка без уплотнения (куски остаются крупными).
    std::mt19937 rng(2024);
    for (int round = 0; round < 60; ++round) {
        const bool big = round % 4 == 3;
        std::string ref = big ? std::string(100 * 1024, 'b') + random_text(rng, 400) : random_text(rng, 400);
        PieceTree t(ref);
        // Немного правок, чтобы куски были разной природы (исходный буфер + добавленные).
        for (int i = 0; i < 5; ++i) {
            const std::size_t p = ref.empty() ? 0 : rng() % ref.size();
            t.insert(p, "~");
            ref.insert(p, "~");
        }
        const TextSnapshot before = t.snapshot();

        // Случайный набор непересекающихся правок по возрастанию: иногда 2, иногда сотни.
        const std::size_t want = round % 3 == 0 ? 2 : 50 + rng() % 200;
        std::vector<std::string> texts;
        texts.reserve(want);
        std::vector<PieceTree::Edit> edits;
        std::size_t pos = 0;
        while (edits.size() < want && pos <= ref.size()) {
            const std::size_t step = big ? 1500 : 8;  // на большом тексте правки реже
            const std::size_t off = pos + (ref.size() > pos ? rng() % std::min<std::size_t>(step, ref.size() - pos + 1) : 0);
            if (off > ref.size()) break;
            const std::size_t len = std::min<std::size_t>(rng() % 4, ref.size() - off);
            texts.push_back(random_text(rng, 3));
            edits.push_back({off, len, texts.back()});
            pos = off + len + (len == 0 ? 1 : 0);  // вставки в одну точку тоже бывают
        }

        std::string expected = ref;
        for (const auto& e : std::views::reverse(edits))
            expected.replace(e.offset, e.length, e.text);

        t.apply(edits);
        REQUIRE(t.text() == expected);
        check_equal(t, expected);
        CHECK(before.text() == ref);  // снапшот до пакета не затронут

        t.insert(t.size(), "tail");  // после пакета дерево остаётся рабочим
        CHECK(t.substr(t.size() - 4, 4) == "tail");
    }
}
