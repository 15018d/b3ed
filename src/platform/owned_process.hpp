// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Короткая операция с собственным деревом процессов. Вызывать только из фонового
// работника: отмена завершает группу/Job, но ожидание kernel I/O может задержаться.
#include "platform/process.hpp"
#include <chrono>
#include <atomic>
#include <mutex>

namespace b3ed::platform {
inline constexpr int kErrorProcessTimeout = -10;
inline constexpr int kErrorProcessOutputLimit = -11;
// cancel отправляет завершение синхронно, не ожидая работника. Регистрация и
// снятие действия защищают pid/HANDLE от повторного использования после cleanup.
class ProcessControl {
public:
    void cancel();
    bool cancelled() const { return cancelled_; }
private:
    friend class ProcessBinding;
    std::atomic<bool> cancelled_{false};
    std::mutex mutex_;
    std::function<void()> terminate_;
};
class ProcessBinding {
public:
    ProcessBinding(std::shared_ptr<ProcessControl> control, std::function<void()> terminate);
    ~ProcessBinding();
    ProcessBinding(const ProcessBinding&) = delete;
    ProcessBinding& operator=(const ProcessBinding&) = delete;
    ProcessBinding(ProcessBinding&&) = delete;
    ProcessBinding& operator=(ProcessBinding&&) = delete;
    void reset();
private:
    std::shared_ptr<ProcessControl> control_;
};
Result<ProcessOutput> run_owned_process(const ProcessOptions& options, std::string_view input,
    std::chrono::steady_clock::time_point deadline, std::size_t output_limit,
    const std::function<bool()>& cancelled = {}, std::shared_ptr<ProcessControl> control = {});
// Внутренний режим executable: POSIX-launcher ждёт разрешение на fd 3 и сообщает
// ошибки exec через fd 4. На Windows запуск защищён атомарным присоединением к Job.
int run_process_launcher(int argc, char* const* argv);
}  // namespace b3ed::platform
