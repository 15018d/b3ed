// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Процессы Windows: отдельные каналы, Job Object и ожидание вне потока интерфейса.
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "platform/fs.hpp"
#include "platform/owned_process.hpp"
#include "platform/windows.hpp"

namespace b3ed::platform {
std::optional<std::filesystem::path> find_executable(std::string_view name) {
    auto query = win::wide(name);
    if (!query || query->empty()) return std::nullopt;
    // .cmd/.bat требуют оболочку: контракт API запускает только executable.
    std::wstring buffer(32768, L'\0');
    const DWORD size = SearchPathW(nullptr, query->c_str(), L".exe",
                                   static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
    if (!size || size >= buffer.size()) return std::nullopt;
    buffer.resize(size);
    const auto attributes = GetFileAttributesW(buffer.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY))
        return std::nullopt;
    return std::filesystem::path(buffer);
}
struct Process::Impl {
    win::Child child;
    std::mutex input_mutex;
    std::atomic<bool> running{true};
    Output output;
    Output errors;
    Exit exited;
    std::jthread output_reader;
    std::jthread error_reader;
    std::jthread waiter;  // первым join, так как он ждёт обоих читателей
    static void read(HANDLE pipe, const Output& sink) {
        std::array<char, 65536> bytes{};
        DWORD count = 0;
        while (ReadFile(pipe, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) &&
               count)
            if (sink) sink({bytes.data(), count});
    }
};
Process::Process(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Result<std::unique_ptr<Process>> Process::start(const ProcessOptions& options, Output on_stdout,
                                                Output on_stderr, Exit on_exit) {
    auto child = win::spawn(options);
    if (!child) return child.error();
    auto impl = std::make_unique<Impl>();
    impl->child = std::move(*child);
    impl->output = std::move(on_stdout);
    impl->errors = std::move(on_stderr);
    impl->exited = std::move(on_exit);
    auto* raw = impl.get();
    raw->output_reader = std::jthread([raw] { Impl::read(raw->child.output.get(), raw->output); });
    raw->error_reader = std::jthread([raw] { Impl::read(raw->child.errors.get(), raw->errors); });
    raw->waiter = std::jthread([raw] {
        WaitForSingleObject(raw->child.process.get(), INFINITE);
        DWORD code = 125;
        GetExitCodeProcess(raw->child.process.get(), &code);
        // Фоновые внуки не удерживают stdout/stderr после выхода лидера.
        TerminateJobObject(raw->child.job.get(), 137);
        raw->output_reader.join();
        raw->error_reader.join();
        raw->running = false;
        if (raw->exited) raw->exited(static_cast<int>(code));
    });
    return std::unique_ptr<Process>(new Process(std::move(impl)));
}
Process::~Process() {
    kill();
    impl_->waiter.join();
}
Status Process::write(std::string_view data) {
    const std::scoped_lock lock(impl_->input_mutex);
    if (!impl_->child.input) return Error{ERROR_BROKEN_PIPE, "Process input is closed"};
    return win::write_pipe(impl_->child.input.get(), data);
}
void Process::close_stdin() {
    const std::scoped_lock lock(impl_->input_mutex);
    impl_->child.input.reset();
}
void Process::kill() {
    TerminateJobObject(impl_->child.job.get(), 137);
}
bool Process::running() const {
    return impl_->running;
}

Result<ProcessOutput> run_owned_process(const ProcessOptions& options, std::string_view input,
                                        std::chrono::steady_clock::time_point deadline,
                                        std::size_t limit, const std::function<bool()>& cancelled,
                                        std::shared_ptr<ProcessControl> control) {
    if (!control) control = std::make_shared<ProcessControl>();
    const auto check = [&]() -> Status {
        if (control->cancelled() || (cancelled && cancelled()))
            return Error{kErrorCancelled, "Process operation cancelled"};
        if (std::chrono::steady_clock::now() >= deadline)
            return Error{kErrorProcessTimeout, "Process operation timed out"};
        return {};
    };
    if (const auto status = check(); !status) return status.error();
    std::mutex mutex;
    std::condition_variable changed;
    ProcessOutput result;
    bool done = false;
    bool overflow = false;
    const auto append = [&](std::string& sink, std::string_view bytes) {
        const std::scoped_lock lock(mutex);
        if (bytes.size() > limit - result.out.size() - result.err.size())
            overflow = true;
        else if (!overflow)
            sink.append(bytes);
        changed.notify_one();
    };
    auto process = Process::start(
        options, [&](auto bytes) { append(result.out, bytes); },
        [&](auto bytes) { append(result.err, bytes); },
        [&](int code) {
            const std::scoped_lock lock(mutex);
            result.exit_code = code;
            done = true;
            changed.notify_one();
        });
    if (!process) return process.error();
    ProcessBinding binding(control, [&] { (*process)->kill(); });
    std::jthread writer([&] {
        const auto written = (*process)->write(input);
        (void)written;
        (*process)->close_stdin();
    });
    std::optional<Error> failure;
    {
        std::unique_lock lock(mutex);
        for (;;) {
            // Пользовательский predicate может брать другие mutex; наш здесь не нужен.
            lock.unlock();
            const auto status = check();
            lock.lock();
            if (!status) {
                failure = status.error();
                break;
            }
            if (overflow) {
                failure =
                    Error{kErrorProcessOutputLimit, "Process output exceeded max_output_bytes"};
                break;
            }
            if (done) break;
            changed.wait_for(lock, std::chrono::milliseconds(20));
        }
    }
    if (failure) (*process)->kill();
    writer.join();
    // Деструктор ждёт callbacks до уничтожения захваченного ими результата.
    binding.reset();
    process->reset();
    if (failure) return *failure;
    return result;
}
Result<ProcessOutput> run_process(const ProcessOptions& options, std::string_view input,
                                  const std::stop_token& stop, std::size_t limit) {
    const auto control = std::make_shared<ProcessControl>();
    const std::stop_callback cancel(stop, [&] { control->cancel(); });
    return run_owned_process(options, input, std::chrono::steady_clock::time_point::max(), limit,
                             {}, control);
}
// Windows запускает suspended-процесс непосредственно в Job Object.
int run_process_launcher(int /*argc*/, char* const* /*argv*/) {
    return 125;
}
}  // namespace b3ed::platform
