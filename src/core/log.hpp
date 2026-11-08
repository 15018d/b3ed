// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Минимальный логгер: уровни, подменяемый приёмник, форматирование через std::format.
//   B3ED_INFO("opened {} ({} bytes)", path, size);

#include <format>
#include <functional>
#include <optional>
#include <string_view>

namespace b3ed::log {

enum class Level { Trace, Debug, Info, Warn, Error };

using Sink = std::function<void(Level, std::string_view file, int line, std::string_view msg)>;

void set_level(Level level) noexcept;
Level level() noexcept;

// Заменить приёмник (по умолчанию — stderr). Пустой sink восстанавливает стандартный.
void set_sink(Sink sink);

void write(Level lvl, std::string_view file, int line, std::string_view msg);

template <class... Args>
void logf(Level lvl, std::string_view file, int line, std::format_string<Args...> fmt,
          Args&&... args) {
    if (lvl < level()) return;
    write(lvl, file, line, std::format(fmt, std::forward<Args>(args)...));
}

std::string_view to_string(Level lvl) noexcept;
// "trace" | "debug" | "info" | "warn" | "error" → уровень.
std::optional<Level> parse_level(std::string_view name) noexcept;
// Уровень из переменной окружения B3ED_LOG (если задана и корректна). Вызывать до
// запуска потоков.
void apply_level_from_env();

}  // namespace b3ed::log

#define B3ED_LOG(lvl, ...) ::b3ed::log::logf(lvl, __FILE__, __LINE__, __VA_ARGS__)
#define B3ED_TRACE(...) B3ED_LOG(::b3ed::log::Level::Trace, __VA_ARGS__)
#define B3ED_DEBUG(...) B3ED_LOG(::b3ed::log::Level::Debug, __VA_ARGS__)
#define B3ED_INFO(...)  B3ED_LOG(::b3ed::log::Level::Info, __VA_ARGS__)
#define B3ED_WARN(...)  B3ED_LOG(::b3ed::log::Level::Warn, __VA_ARGS__)
#define B3ED_ERROR(...) B3ED_LOG(::b3ed::log::Level::Error, __VA_ARGS__)
