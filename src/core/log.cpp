// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/log.hpp"

#include <atomic>
#include <cstdio>
#include <mutex>

namespace b3ed::log {
namespace {

// Глобальное состояние логгера — намеренно: лог доступен из любого места программы.
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
#ifdef NDEBUG
std::atomic<Level> g_level{Level::Info};
#else
std::atomic<Level> g_level{Level::Debug};
#endif

std::mutex g_mutex;  // защищает g_sink и сериализует вывод
Sink g_sink;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

std::string_view basename(std::string_view path) {
    const auto pos = path.find_last_of("/\\");
    return pos == std::string_view::npos ? path : path.substr(pos + 1);
}

}  // namespace

void set_level(Level level) noexcept { g_level.store(level, std::memory_order_relaxed); }
Level level() noexcept { return g_level.load(std::memory_order_relaxed); }

void set_sink(Sink sink) {
    const std::scoped_lock lock(g_mutex);
    g_sink = std::move(sink);
}

void write(Level lvl, std::string_view file, int line, std::string_view msg) {
    const std::scoped_lock lock(g_mutex);
    if (g_sink) {
        g_sink(lvl, file, line, msg);
        return;
    }
    const std::string out =
        std::format("[{}] {}:{}: {}\n", to_string(lvl), basename(file), line, msg);
    std::fwrite(out.data(), 1, out.size(), stderr);
}

std::string_view to_string(Level lvl) noexcept {
    switch (lvl) {
        case Level::Trace: return "trace";
        case Level::Debug: return "debug";
        case Level::Info:  return "info";
        case Level::Warn:  return "warn";
        case Level::Error: return "error";
    }
    return "?";
}

}  // namespace b3ed::log
