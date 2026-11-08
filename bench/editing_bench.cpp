// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Замеры мультикурсорного редактирования и поиска. Запуск из release-сборки:
//   ./b3ed_editing_bench [курсоров]
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/editing.hpp"
#include "core/regex.hpp"
#include "core/replace.hpp"
#include "core/search.hpp"

namespace {

template <class Fn>
double time_ms(Fn&& fn) {
    const auto t0 = std::chrono::steady_clock::now();
    fn();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace

int main(int argc, char** argv) {
    using namespace b3ed;
    const std::size_t cursors = argc > 1 ? std::strtoul(argv[1], nullptr, 10) : 100'000;

    std::string text;
    for (std::size_t i = 0; i < cursors; ++i) text += "value_" + std::to_string(i) + " = 0;\n";
    Document doc(text, LineEnding::LF);

    std::vector<Selection> v;
    v.reserve(cursors);
    for (std::size_t i = 0; i < cursors; ++i) v.push_back(Selection::caret(doc.text().line_end(i)));
    SelectionSet sels(std::move(v));
    std::printf("%zu cursors, %zu bytes\n", sels.size(), doc.text().size());

    constexpr int kKeys = 10;
    double worst = 0;
    const double typing = time_ms([&] {
        for (int k = 0; k < kKeys; ++k) {
            const double t = time_ms([&] { (void)editing::insert_text(doc, sels, "x"); });
            worst = std::max(worst, t);
        }
    });
    std::printf("type %d chars:        %8.1f ms total, %6.1f ms worst keystroke\n", kKeys, typing, worst);
    std::printf("backspace %d times:   %8.1f ms\n", kKeys, time_ms([&] {
                    for (int k = 0; k < kKeys; ++k) (void)editing::delete_backward(doc, sels);
                }));
    std::printf("move word left:       %8.1f ms\n", time_ms([&] {
                    sels = editing::move(doc.text(), sels, editing::Motion::WordLeft, false);
                }));
    std::printf("undo + redo:          %8.1f ms\n", time_ms([&] {
                    (void)editing::undo(doc, sels);
                    (void)editing::redo(doc, sels);
                }));
    std::size_t plain_matches = 0;
    const double plain_ms = time_ms([&] { plain_matches = find_all(doc.text(), "value_").size(); });
    std::printf("find_all \"value_\":   %8.1f ms (%zu matches)\n", plain_ms, plain_matches);
    std::printf("find_all ci+word:     %8.1f ms\n", time_ms([&] {
                    (void)find_all(doc.text(), "VALUE_1", {.case_sensitive = false, .whole_word = true});
                }));
    auto rx = Regex::compile("value_(\\d+)7 = ");
    if (!rx) return 1;
    std::size_t n = 0;
    // Замер — в отдельной переменной: порядок вычисления аргументов printf не определён.
    const double regex_ms = time_ms([&] {
        (void)for_each_regex_match(doc.text(), *rx, {0, doc.text().size()},
                                   [&](const RegexMatch&) { return ++n > 0; });
    });
    std::printf("regex find_all:       %8.1f ms (%zu matches, jit=%d)\n", regex_ms, n, rx->jit() ? 1 : 0);
    auto plan = plan_regex_replace(doc.text(), *rx, "v$1", {0, doc.text().size()});
    std::printf("regex replace all:    %8.1f ms\n", time_ms([&] {
                    SelectionSet s;
                    (void)apply_replacements(doc, s, plan ? *plan : std::vector<TextReplacement>{});
                }));
    return 0;
}
