// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Запуск внешних программ (git, языковые серверы, позже — терминал) без оболочки:
// аргументы передаются как есть, никакой интерпретации строки командной оболочкой.
//
// run_process — запустить и дождаться (для фоновых потоков: блокирует): stdin пишется,
// stdout и stderr читаются одновременно — процесс не повиснет на заполненном канале.
// Отмена — через stop_token (процесс убивается), вывод больше предела — ошибка.
// Process — долгоживущий процесс (языковой сервер): stdout и stderr читают свои потоки и
// отдают данные колбэками (на этих потоках), запись в stdin — блокирующая (вызывающий —
// свой поток-писатель), завершение — колбэком. Деструктор убивает процесс и ждёт потоки.
// Linux — posix_spawnp, Windows — CreateProcessW (окно консоли не появляется).

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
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

// Найти программу в PATH (на Windows — и с расширениями из PATHEXT); nullopt — нет.
std::optional<std::filesystem::path> find_executable(std::string_view name);

// Запустить, передать input на stdin и дождаться завершения. Вывод (stdout + stderr) больше
// output_limit байт — процесс убивается, ошибка.
Result<ProcessOutput> run_process(const ProcessOptions& options, std::string_view input = {},
                                  const std::stop_token& stop = {},
                                  std::size_t output_limit = std::size_t{256} << 20U);

class Process {
public:
    using Output = std::function<void(std::string_view data)>;  // на потоке чтения
    using Exit = std::function<void(int exit_code)>;            // после конца stdout и stderr

    static Result<std::unique_ptr<Process>> start(const ProcessOptions& options, Output on_stdout, Output on_stderr,
                                                  Exit on_exit);
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    Process(Process&&) = delete;
    Process& operator=(Process&&) = delete;
    ~Process();

    // Записать в stdin целиком (блокирует, пока процесс не прочитает). Ошибка — процесс
    // закрыл stdin или завершился.
    Status write(std::string_view data);
    void close_stdin();
    void kill();  // завершить немедленно (SIGKILL / TerminateProcess)
    bool running() const;

    struct Impl;

private:
    explicit Process(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// Короткоживущий процесс с неблокирующим освобождением. Отмена посылает kill,
// а ожидание потоков/процесса выполняется вне вызывающего потока. Квота включает
// ещё не завершившуюся очистку: зависшие системные вызовы не накапливаются без границ.
class BackgroundProcess {
public:
    static constexpr std::size_t kLimit = 32;
    static Result<std::unique_ptr<BackgroundProcess>> start(const ProcessOptions& options,
        Process::Output on_stdout, Process::Output on_stderr, Process::Exit on_exit);
    ~BackgroundProcess();
    BackgroundProcess(const BackgroundProcess&) = delete;
    BackgroundProcess& operator=(const BackgroundProcess&) = delete;
    BackgroundProcess(BackgroundProcess&&) = delete;
    BackgroundProcess& operator=(BackgroundProcess&&) = delete;
private:
    struct Lease;
    BackgroundProcess(std::unique_ptr<Process> process, std::shared_ptr<Lease> lease);
    std::unique_ptr<Process> process_;
    std::shared_ptr<Lease> lease_;
};

}  // namespace b3ed::platform
