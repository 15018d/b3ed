// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Грубые замеры PieceTree. Запускать из release-сборки: ./b3ed_bench [MiB]
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

#include "core/piece_tree.hpp"

namespace {

template <class Fn>
double time_ms(Fn&& fn) {
    const auto t0 = std::chrono::steady_clock::now();
    fn();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
        .count();
}

}  // namespace

int main(int argc, char** argv) {
    const std::size_t mib = argc > 1 ? std::strtoul(argv[1], nullptr, 10) : 256;
    std::string text;
    text.reserve(mib << 20);
    for (std::size_t i = 0; text.size() < (mib << 20); ++i)
        text += "int value_" + std::to_string(i) + " = compute(" + std::to_string(i) + ");\n";

    std::mt19937_64 rng(42);
    b3ed::PieceTree tree;
    std::printf("load %zu MiB:               %8.1f ms\n", mib,
                time_ms([&] { tree = b3ed::PieceTree(text); }));
    std::printf("  lines: %zu, pieces: %zu\n", tree.line_count(), tree.piece_count());

    constexpr int kEdits = 1'000'000;
    std::size_t sink = 0;
    std::printf("%d line() on fresh file:  %8.1f ms\n", kEdits, time_ms([&] {
                    for (int i = 0; i < kEdits; ++i)
                        sink += tree.line(rng() % tree.line_count()).size();
                }));

    std::printf("%d random inserts:     %8.1f ms\n", kEdits, time_ms([&] {
                    for (int i = 0; i < kEdits; ++i) tree.insert(rng() % tree.size(), "ab");
                }));
    std::printf("  pieces after: %zu\n", tree.piece_count());

    std::printf("%d typing at one spot: %8.1f ms\n", kEdits, time_ms([&] {
                    const std::size_t pos = tree.size() / 2;
                    for (std::size_t i = 0; i < kEdits; ++i) tree.insert(pos + i, "x");
                }));

    const std::size_t lines = tree.line_count();
    std::printf("%d line_start + line():  %8.1f ms\n", kEdits, time_ms([&] {
                    for (int i = 0; i < kEdits; ++i) sink += tree.line(rng() % lines).size();
                }));
    std::printf("%d line_of_offset:       %8.1f ms\n", kEdits, time_ms([&] {
                    for (int i = 0; i < kEdits; ++i) sink += tree.line_of_offset(rng() % tree.size());
                }));
    std::printf("%d snapshots:            %8.1f ms\n", kEdits, time_ms([&] {
                    for (int i = 0; i < kEdits; ++i) sink += tree.snapshot().size();
                }));
    std::printf("full text() copy:              %8.1f ms\n",
                time_ms([&] { sink += tree.text().size(); }));
    return sink == 0;
}
