// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Повторяемые замеры поиска без окна; создание документа не входит в замер.
#include <chrono>
#include <cstdio>

#include "core/document.hpp"
#include "core/find.hpp"

int main() {
    using namespace b3ed;
    constexpr std::size_t kSize = std::size_t{16} << 20;
    const Document document(std::string(kSize, 'a'), LineEnding::LF);
    for (const bool regex : {false, true}) {
        auto finder = Finder::create({.pattern = "aa", .regex = regex, .case_sensitive = true});
        if (!finder) return 1;
        const auto start = std::chrono::steady_clock::now();
        const auto match = finder->find_prev(document.text(), kSize, false);
        const auto elapsed =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count();
        if (!match || *match != TextRange{kSize - 2, kSize}) return 1;
        std::printf("previous %s, 16 MiB dense: %.3f ms\n", regex ? "regex" : "plain", elapsed);
    }
    const auto finder = Finder::create({.pattern = "missing", .case_sensitive = false});
    if (!finder) return 1;
    const auto start = std::chrono::steady_clock::now();
    const auto matches = finder->find_all(document.text(), {0, kSize}, 10000);
    const auto elapsed =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (!matches || !matches->empty()) return 1;
    std::printf("all plain, 16 MiB absent, ignore case: %.3f ms\n", elapsed);
}
