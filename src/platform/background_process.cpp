// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Владение отменённым процессом передаётся фоновому сборщику; UI и сервис не join-ят I/O.
#include "platform/process.hpp"
#include "core/operation_slot.hpp"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace b3ed::platform {
namespace {
std::atomic<std::size_t>& live_processes() {
    static std::atomic<std::size_t> count{0};
    return count;
}
}

struct BackgroundProcess::Lease {
    explicit Lease(OperationSlot reservation) : slot(std::move(reservation)) {}
    OperationSlot slot;
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    Lease(Lease&&) = delete;
    Lease& operator=(Lease&&) = delete;
    std::mutex mutex;
    std::condition_variable condition;
    bool released = false;
    std::unique_ptr<Process> retired;
    void release(std::unique_ptr<Process> process) {
        {
            const std::scoped_lock lock(mutex);
            retired = std::move(process); released = true;
        }
        condition.notify_one();
    }
    void collect() {
        std::unique_lock lock(mutex);
        condition.wait(lock, [&] { return released; });
        auto process = std::move(retired);
        lock.unlock();
        process.reset();
    }
};

BackgroundProcess::BackgroundProcess(std::unique_ptr<Process> process, std::shared_ptr<Lease> lease)
    : process_(std::move(process)), lease_(std::move(lease)) {}

Result<std::unique_ptr<BackgroundProcess>> BackgroundProcess::start(const ProcessOptions& options,
    Process::Output on_stdout, Process::Output on_stderr, Process::Exit on_exit) {
    auto slot = acquire_operation_slot(live_processes(), kLimit);
    if (!slot) return Error{0, "Background process capacity is exhausted"};
    auto lease = std::make_shared<Lease>(std::move(slot));
    // Резервируем сборщик до запуска потомка: отмена не создаёт новые потоки и не
    // зависит от наличия ресурсов для std::thread в noexcept-деструкторе.
    try {
        std::thread([lease] { lease->collect(); }).detach();
    } catch (const std::system_error& error) {
        return Error{error.code().value(), "Cannot start background process collector"};
    }
    auto process = Process::start(options, std::move(on_stdout), std::move(on_stderr), std::move(on_exit));
    if (!process) { lease->release(nullptr); return process.error(); }
    (*process)->close_stdin();
    return std::unique_ptr<BackgroundProcess>(new BackgroundProcess(std::move(*process), std::move(lease)));
}

BackgroundProcess::~BackgroundProcess() {
    process_->kill();
    // Сборщик не обращается к своему прежнему владельцу. Даже процесс в kernel I/O
    // удерживает только собственные каналы/колбэки и один из 32 слотов до очистки.
    lease_->release(std::move(process_));
}
}  // namespace b3ed::platform
