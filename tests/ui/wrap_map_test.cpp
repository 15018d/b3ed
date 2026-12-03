// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <random>
#include <string>
#include <vector>

#include "core/document.hpp"
#include "core/utf8.hpp"
#include "core/grapheme.hpp"
#include "ui/wrap_map.hpp"

using namespace b3ed;
using namespace b3ed::ui;

namespace {

std::vector<std::uint32_t> starts(std::string_view line, float width) {
    CellMeasurer m(10, 20);
    return wrap_line(line, m.layout(line), width).starts;
}

}  // namespace

TEST_CASE("wrap_line: breaks after spaces, splits long words, keeps indent") {
    using V = std::vector<std::uint32_t>;
    CHECK(starts("short", 100) == V{0});
    CHECK(starts("aaaa bbbb cccc", 60) == V{0, 5, 10});  // разрывы после пробелов
    CHECK(starts("abcdefghij", 40) == V{0, 4, 8});        // слово длиннее ряда — по символам
    CHECK(starts("", 40) == V{0});
    CHECK(starts("aa  bb", 30) == V{0, 4});               // пробелы висят в конце ряда

    CellMeasurer m(10, 20);
    const std::string line = "    foo bar baz qux";
    const LineWrap w = wrap_line(line, m.layout(line), 100);
    CHECK(w.indent == 40);  // продолжения — с отступом строки
    REQUIRE(w.rows() >= 2);
    for (std::size_t r = 1; r < w.rows(); ++r) CHECK(w.starts[r] > w.starts[r - 1]);

    SUBCASE("row_of, x_in_row and hit") {
        const std::string text = "aaaa bbbb cccc";
        const LineLayout& l = m.layout(text);
        const LineWrap ww = wrap_line(text, l, 60);
        CHECK(ww.row_of(0) == 0);
        CHECK(ww.row_of(4) == 0);
        CHECK(ww.row_of(5) == 1);  // граница рядов — в следующем ряду
        CHECK(ww.row_of(14) == 2);
        CHECK(ww.x_in_row(l, 7) == doctest::Approx(20));
        CHECK(ww.hit(l, 1, 20) == 7);
        CHECK(ww.hit(l, 0, 1000) == 4);  // конец ряда-продолжения недостижим — последний символ ряда
        CHECK(ww.hit(l, 2, 1000) == 14);  // последний ряд — до конца строки
    }
}

TEST_CASE("wrap_map: geometry with estimates and exact wraps") {
    CellMeasurer m(10, 20);
    const PieceTree t("short\n" + std::string(25, 'x') + "\n\nend");
    WrapMap w(m);
    w.set_width(100, t);  // 10 ячеек
    CHECK(w.rows_in(0) == 1);
    CHECK(w.rows_in(1) == 3);  // 25 символов → 3 ряда (оценка)
    CHECK(w.rows_in(2) == 1);
    CHECK(w.total_rows() == 6);
    CHECK(w.first_row(3) == 5);
    CHECK(w.line_of_row(0) == 0);
    CHECK(w.line_of_row(2) == 1);
    CHECK(w.line_of_row(4) == 2);
    CHECK(w.line_of_row(100) == 3);

    const LineWrap& exact = w.wrap(t, 1);
    CHECK(exact.rows() == 3);

    w.set_width(0, t);  // выключили
    CHECK_FALSE(w.enabled());
    CHECK(w.total_rows() == 4);
    CHECK(w.first_row(2) == 2);
    CHECK(w.wrap(t, 1).rows() == 1);
}

TEST_CASE("wrap_map: incremental updates match a full rebuild (randomized)") {
    CellMeasurer m(10, 20);
    std::mt19937 rng(77);
    for (int round = 0; round < 20; ++round) {
        std::string initial;
        for (int i = 0; i < 30; ++i) initial += std::string(rng() % 40, 'a' + static_cast<char>(rng() % 3)) + "\n";
        Document doc(initial, LineEnding::LF);
        WrapMap inc(m);
        inc.set_width(100, doc.text());
        Connection conn = doc.on_change().connect([&](const DocumentChange& c) { inc.on_change(c.before, c.after, c.changes); });

        for (int step = 0; step < 40; ++step) {
            const std::size_t size = doc.text().size();
            // Сначала все тексты, потом string_view на них: рост вектора строк инвалидирует
            // view (короткие строки хранятся внутри объекта и переезжают при реаллокации).
            const std::string pieces[] = {"", "x", "\n", "hello world\nmore",
                                          std::string(35, 'z') + "\n" + std::string(12, 'q')};
            struct Planned {
                std::size_t off, len, piece;
            };
            std::vector<Planned> plan;
            std::size_t pos = 0;
            const int n = 1 + static_cast<int>(rng() % 3);  // иногда пакет правок
            for (int e = 0; e < n && pos <= size; ++e) {
                const std::size_t off = pos + (rng() % (size - pos + 1)) / 2;
                const std::size_t len = std::min<std::size_t>(rng() % 30, size - off);
                plan.push_back({off, len, rng() % std::size(pieces)});
                pos = off + len + 1;
            }
            std::vector<TextEdit> edits;
            for (const Planned& p : plan) edits.push_back({p.off, p.len, pieces[p.piece]});
            if (rng() % 4 == 0) {
                doc.undo();  // результат не важен: отменять может быть нечего
            } else {
                REQUIRE(doc.apply(edits));
            }

            WrapMap fresh(m);
            fresh.set_width(100, doc.text());
            REQUIRE(inc.total_rows() == fresh.total_rows());
            for (std::size_t l = 0; l < doc.text().line_count(); ++l) REQUIRE(inc.first_row(l) == fresh.first_row(l));
        }
    }
}

TEST_CASE("wrap_map: streaming estimate matches per-line estimate across chunk boundaries") {
    CellMeasurer m(10, 20, 4);
    std::mt19937 rng(9);
    // Включая битые последовательности: обрезанный символ перед '\n' и одиночные байты продолжения.
    const std::string pieces[] = {"a", "Я", "漢", "\t", "e\xCC\x81", " ", "\n", "😀", "\xE2\n", "\x80", "\xF0\x9F"};
    for (int round = 0; round < 30; ++round) {
        std::string text;
        for (int i = 0; i < 400; ++i) text += pieces[rng() % std::size(pieces)];
        // Фрагментированное дерево: символы режутся границами кусков.
        PieceTree tree;
        for (std::size_t pos = 0; pos < text.size();) {
            const std::size_t n = std::min<std::size_t>(1 + rng() % 5, text.size() - pos);
            tree.insert(tree.size(), text.substr(pos, n));
            tree.insert(0, "#");
            tree.erase(0, 1);
            pos += n;
        }
        WrapMap streamed(m);
        streamed.set_width(50, tree);  // reset(): потоковый проход
        // Эталон: построчно, теми же правилами.
        std::size_t row = 0;
        for (std::size_t line = 0; line < tree.line_count(); ++line) {
            const std::string s = tree.line(line);
            std::uint32_t cells = 0;
            for (std::size_t i = 0; i < s.size();) {
                const auto d = utf8::decode(s, i);
                cells = d.cp == U'\t' ? ((cells / 4) + 1) * 4 : cells + static_cast<std::uint32_t>(estimate_cells(d.cp));
                i += d.len;
            }
            REQUIRE(streamed.first_row(line) == row);
            row += std::max<std::size_t>(1, (cells * 10 + 49) / 50);
        }
        REQUIRE(streamed.total_rows() == row);
    }
}

TEST_CASE("wrap_line graphemes: one wide cluster stays whole without an empty final row") {
    const std::string cluster = "👩🏽‍💻";
    CellMeasurer m(30, 20);
    const auto& layout = m.layout(cluster); const auto wrapped = wrap_line(cluster, layout, 10);
    CHECK(wrapped.starts == std::vector<std::uint32_t>{0});
    const std::string text = "a" + cluster + "b";
    const auto& composed = m.layout(text); const auto rows = wrap_line(text, composed, 35);
    CHECK(rows.starts == std::vector<std::uint32_t>{0, 1, 16});
    for (const auto start : rows.starts) CHECK(grapheme::is_boundary(text, start));
}

TEST_CASE("wrap_line: boundary side distinguishes the end from the next row start") {
    CellMeasurer m(10, 20);
    const auto& layout = m.layout("  abc defghijkl");
    const auto wrap = wrap_line("  abc defghijkl", layout, 80);
    REQUIRE(wrap.starts == std::vector<std::uint32_t>{0, 6, 12});
    CHECK(wrap.row_of(6) == 1);
    CHECK(wrap.row_of(6, true) == 0);
    CHECK(wrap.row_of(0, true) == 0);
    CHECK(wrap.row_of(7, true) == 1);
    CHECK(wrap.x_in_row(layout, 6) == doctest::Approx(20));
    CHECK(wrap.x_in_row(layout, 6, true) == doctest::Approx(60));
    CHECK(wrap.hit(layout, 0, 1000) == 5);
    CHECK(wrap.hit(layout, 0, 1000, true) == 6);
}

TEST_CASE("wrap map: long unique lines stay within the cache byte budget") {
    CellMeasurer measurer(10, 20);
    WrapMap map(measurer);
    std::string text;
    const std::string line(256 * 1024, 'x');
    for (int i = 0; i < 40; ++i) text += std::to_string(i) + line + "\n";
    const PieceTree document(text);
    map.set_width(800, document);
    for (std::size_t i = 0; i < 40; ++i) {
        CHECK(map.wrap(document, i).rows() > 1);
        CHECK(map.cached_bytes() <= WrapMap::kMaxCacheBytes);
    }
    CHECK(map.cached_bytes() > 0);
    map.reset(document);
    CHECK(map.cached_bytes() == 0);
}
