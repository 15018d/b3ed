// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Запуск внешних программ (git, позже — языковые серверы и терминал) без оболочки:
// аргументы передаются как есть, никакой интерпретации строки командной оболочкой.
//
// run_process — запустить и дождаться (для фоновых потоков: блокирует): stdin пишется,
// stdout и stderr читаются одновременно — процесс не повиснет на заполненном канале.
// Отмена — через stop_token (процесс убивается), вывод больше предела — ошибка.
// Linux — posix_spawnp, Windows — CreateProcessW (окно консоли не появляется).

#include <cstddef>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/result.hpp"

namespace b3ed::platform {

// NOLINTBEGIN(readability-redundant-member-init): явные «= {}» нужны GCC для designated init
struct ProcessOptions {
    std::vector<std::string> argv = {};  // argv[0] — программа (ищется в PATH)
    std::filesystem::path cwd = {};      // пусто — текущий каталог
    // Переменные окружения поверх унаследованных ("NAME", "value").
    std::vector<std::pair<std::string, std::string>> env = {};
};
// NOLINTEND(readability-redundant-member-init)

struct ProcessOutput {
    int exit_code = 0;  // код выхода; убит сигналом — 128 + номер сигнала
    std::string out;
    std::string err;
};

// Код ошибки: программа не найдена (не установлена, нет в PATH).
inline constexpr int kErrorNotFound = -3;
// Код ошибки: отменено через stop_token.
inline constexpr int kErrorCancelled = -4;

// Запустить, передать input на stdin и дождаться завершения. Вывод (stdout + stderr) больше
// output_limit байт — процесс убивается, ошибка.
Result<ProcessOutput> run_process(const ProcessOptions& options, std::string_view input = {},
                                  const std::stop_token& stop = {},
                                  std::size_t output_limit = std::size_t{256} << 20U);

}  // namespace b3ed::platform
