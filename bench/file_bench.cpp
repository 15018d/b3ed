// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Замеры сериализации UTF-8/LF и поиска открытого буфера. Release-сборка:
// b3ed_file_bench [МиБ текста, 1–256]. Файлы на диске не создаются.

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

#include "core/document.hpp"
#include "workspace/workspace.hpp"

namespace {

template <class Fn>
double median_ms(std::size_t repeats, const Fn& fn) {
    std::array<double, 7> samples{};
    for (auto& sample : samples) {
        const auto start = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < repeats; ++i) fn();
        sample = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                     .count() /
                 static_cast<double>(repeats);
    }
    std::ranges::sort(samples);
    return samples[samples.size() / 2];
}

}  // namespace

int main(int argc, char* const argv[]) {
    using namespace b3ed;
    std::size_t mib = 16;
    if (argc > 2) return 2;
    if (argc == 2) {
        const std::string_view argument(argv[1]);
        const auto [end, error] =
            std::from_chars(argument.data(), argument.data() + argument.size(), mib);
        if (error != std::errc{} || end != argument.data() + argument.size() || mib == 0 ||
            mib > 256)
            return 2;
    }
    const auto size = mib * 1024 * 1024;
    const std::string_view line = "int value = 42; // данные\n";
    std::string text;
    text.reserve(size + line.size());
    while (text.size() < size) text.append(line);
    text.resize(size);
    const Document document = Document::from_bytes(std::move(text));
    std::size_t serialized = 0;
    bool failed = false;
    const auto save_ms = median_ms(20, [&] {
        if (!document.serialize([&](std::string_view chunk) -> Status {
                serialized += chunk.size();
                return {};
            }))
            failed = true;
    });
    if (failed || serialized != size * 20 * 7) return 1;
    std::cout << std::format("UTF-8/LF serialization ({} MiB): {:.3f} ms/save\n", mib, save_ms);

    Workspace workspace;
    const auto base = std::filesystem::temp_directory_path() / "b3ed-bench-unsaved";
    std::filesystem::path target;
    Buffer* expected = nullptr;
    for (std::size_t i = 0; i < 128; ++i) {
        target = base / (std::to_string(i) + ".txt");
        expected = &workspace.add(std::make_unique<Buffer>(std::make_shared<Document>(), target));
    }
    std::size_t found = 0;
    const auto find_ms = median_ms(200, [&] {
        if (workspace.find(target) == expected) ++found;
    });
    if (found != std::size_t{200} * 7) return 1;
    std::cout << std::format("Exact path lookup (128 unsaved buffers): {:.3f} ms/query\n", find_ms);
}
