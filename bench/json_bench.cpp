// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Стоимость JSON для больших текстов IPC, отдельно от Lua, процессов и каналов.
#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>

#include "core/json.hpp"

namespace {
template <class Fn>
bool measure(std::string_view input, std::string_view phase, const Fn& fn) {
    const auto wall = std::chrono::steady_clock::now();
    const auto cpu = std::clock();
    const bool ok = fn();
    const auto ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - wall).count();
    std::cout << input << ' ' << phase << " wall_ms=" << ms
              << " cpu_ms=" << 1000.0 * static_cast<double>(std::clock() - cpu) / CLOCKS_PER_SEC
              << " status=" << (ok ? "ok" : "failed") << '\n';
    return ok;
}

bool run(std::string_view name, std::string text) {
    const b3ed::json::Value value(std::move(text));
    std::string encoded;
    const bool written = measure(name, "write", [&] {
        encoded = b3ed::json::write(value, {.indent = 0});
        return !encoded.empty();
    });
    const bool parsed = measure(name, "parse", [&] {
        const auto result = b3ed::json::parse(encoded);
        return result && *result == value;
    });
    std::cout << name << " wire_bytes=" << encoded.size() << '\n';
    return written && parsed;
}
}  // namespace

int main() {
    std::cout << std::fixed << std::setprecision(3);
    bool ok = run("nul", std::string(1048000, '\0'));
    ok = run("ascii", std::string(1048000, 'a')) && ok;
    std::string mixed;
    while (mixed.size() < 1048000) mixed += "text: Я🙂\t\n\"\\\x01";
    ok = run("mixed", std::move(mixed)) && ok;
    return ok ? 0 : 1;
}
