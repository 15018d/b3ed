// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Job Object удерживает потомков операции; наследуются только её три stdio-канала.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <thread>
#include <system_error>
#include "platform/owned_process.hpp"
#include "platform/process_win32_helpers.hpp"

namespace b3ed::platform {
namespace {
class WinHandle {
public:
    WinHandle() = default;
    explicit WinHandle(HANDLE value) : value_(value) {}
    WinHandle(const WinHandle&) = delete;
    WinHandle& operator=(const WinHandle&) = delete;
    WinHandle(WinHandle&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}
    WinHandle& operator=(WinHandle&& other) noexcept {
        if (this != &other) { reset(); value_ = std::exchange(other.value_, nullptr); }
        return *this;
    }
    ~WinHandle() { reset(); }
    HANDLE get() const { return value_; }
    void reset() { if (value_ && value_ != INVALID_HANDLE_VALUE) ::CloseHandle(value_); value_ = nullptr; }
private:
    HANDLE value_ = nullptr;
};
struct Pipe {
    WinHandle parent;
    WinHandle child;
};
Result<Pipe> make_owned_pipe(bool child_reads) {
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE read = nullptr;
    HANDLE write = nullptr;
    if (!::CreatePipe(&read, &write, &security, 0)) return Error{static_cast<int>(::GetLastError()), "Cannot create process pipe"};
    Pipe pipe{WinHandle(child_reads ? write : read), WinHandle(child_reads ? read : write)};
    if (!::SetHandleInformation(pipe.parent.get(), HANDLE_FLAG_INHERIT, 0))
        return Error{static_cast<int>(::GetLastError()), "Cannot configure process pipe"};
    return pipe;
}
std::wstring sorted_environment(const ProcessOptions& options) {
    const auto block = win32::environment_block(options);
    if (block.empty()) return {};
    std::vector<std::wstring> entries;
    for (std::size_t at = 0; at < block.size() && block[at] != L'\0';) {
        const auto end = block.find(L'\0', at);
        entries.emplace_back(block.substr(at, end - at)); at = end + 1;
    }
    std::ranges::sort(entries, [](const auto& a, const auto& b) {
        return ::CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    std::wstring result;
    for (const auto& entry : entries) { result += entry; result += L'\0'; }
    result += L'\0'; return result;
}
struct ProcessStreams {
    std::atomic<std::size_t> bytes{0};
    std::atomic<bool> overflow{false};
    std::atomic<DWORD> error{ERROR_SUCCESS};
    std::string out;
    std::string err;
    void read(WinHandle pipe, std::string& output, std::size_t limit) {
        std::array<char, 65536> buffer{};
        for (;;) {
            DWORD size = 0;
            if (!::ReadFile(pipe.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &size, nullptr)) {
                const auto code = ::GetLastError();
                if (code != ERROR_BROKEN_PIPE && code != ERROR_OPERATION_ABORTED) error = code;
                break;
            }
            if (size == 0) break;
            const auto before = bytes.fetch_add(size);
            if (before > limit || size > limit - before) { overflow = true; break; }
            output.append(buffer.data(), size);
        }
    }
};
class TerminateJobOnExit {
public:
    explicit TerminateJobOnExit(HANDLE job) : job_(job) {}
    TerminateJobOnExit(const TerminateJobOnExit&) = delete;
    TerminateJobOnExit& operator=(const TerminateJobOnExit&) = delete;
    TerminateJobOnExit(TerminateJobOnExit&&) = delete;
    TerminateJobOnExit& operator=(TerminateJobOnExit&&) = delete;
    ~TerminateJobOnExit() { ::TerminateJobObject(job_, 1); }
private:
    HANDLE job_;
};
}

Result<ProcessOutput> run_owned_process(const ProcessOptions& options, std::string_view input,
    std::chrono::steady_clock::time_point deadline, std::size_t output_limit, const std::function<bool()>& cancelled,
    std::shared_ptr<ProcessControl> control) {
    using Clock = std::chrono::steady_clock;
    if (!control) control = std::make_shared<ProcessControl>();
    if (options.argv.empty()) return Error{0, "No program to run"};
    if ((cancelled && cancelled()) || control->cancelled()) return Error{kErrorCancelled, "Process operation cancelled"};
    if (Clock::now() >= deadline) return Error{kErrorProcessTimeout, "Process operation timed out"};
    if (!options.cwd.empty()) {
        std::error_code error;
        if (!std::filesystem::is_directory(options.cwd, error))
            return Error{error ? error.value() : static_cast<int>(ERROR_PATH_NOT_FOUND), "Process working directory is unavailable"};
    }
    if ((cancelled && cancelled()) || control->cancelled()) return Error{kErrorCancelled, "Process operation cancelled"};
    if (Clock::now() >= deadline) return Error{kErrorProcessTimeout, "Process operation timed out"};
    auto in = make_owned_pipe(true); if (!in) return in.error();
    auto out = make_owned_pipe(false); if (!out) return out.error();
    auto err = make_owned_pipe(false); if (!err) return err.error();
    const WinHandle job(::CreateJobObjectW(nullptr, nullptr));
    if (!job.get()) return Error{static_cast<int>(::GetLastError()), "Cannot create process job"};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!::SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return Error{static_cast<int>(::GetLastError()), "Cannot configure process job"};
    const ProcessBinding binding(control, [handle = job.get()] { ::TerminateJobObject(handle, 1); });
    win32::ProcessStartup startup;
    if (const auto ready = startup.initialize(in->child.get(), out->child.get(), err->child.get(), job.get()); !ready) return ready.error();
    auto command = win32::command_line(options);
    auto environment = sorted_environment(options);
    const auto cwd = options.cwd.wstring();
    PROCESS_INFORMATION info{};
    if (!::CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
        CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
        environment.empty() ? nullptr : environment.data(), cwd.empty() ? nullptr : cwd.c_str(), startup.info(), &info)) {
        const auto error = ::GetLastError();
        return Error{error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? kErrorNotFound : static_cast<int>(error),
            "Cannot start process"};
    }
    const WinHandle process(info.hProcess);
    const WinHandle primary_thread(info.hThread);
    in->child.reset(); out->child.reset(); err->child.reset();
    ProcessStreams streams;
    std::vector<std::jthread> threads;
    // При любом исключении job завершается раньше join частично созданных I/O
    // потоков. Они не могут удержать unwind на живом процессе, не читающем stdin.
    const TerminateJobOnExit cleanup(job.get());
    try {
        threads.emplace_back([pipe = std::move(out->parent), &streams, output_limit]() mutable { streams.read(std::move(pipe), streams.out, output_limit); });
        threads.emplace_back([pipe = std::move(err->parent), &streams, output_limit]() mutable { streams.read(std::move(pipe), streams.err, output_limit); });
        threads.emplace_back([pipe = std::move(in->parent), input]() mutable {
            while (!input.empty()) {
                DWORD size = 0;
                if (!::WriteFile(pipe.get(), input.data(), static_cast<DWORD>(std::min(input.size(), std::size_t{65536})), &size, nullptr) || size == 0) break;
                input.remove_prefix(size);
            }
        });
    } catch (const std::system_error& error) {
        ::TerminateJobObject(job.get(), 1); threads.clear(); ::WaitForSingleObject(process.get(), INFINITE);
        return Error{error.code().value(), "Cannot start process I/O workers"};
    }
    std::optional<Error> failure;
    if (::ResumeThread(primary_thread.get()) == static_cast<DWORD>(-1)) failure = Error{static_cast<int>(::GetLastError()), "Cannot resume process"};
    while (!failure) {
        if ((cancelled && cancelled()) || control->cancelled()) failure = Error{kErrorCancelled, "Process operation cancelled"};
        else if (Clock::now() >= deadline) failure = Error{kErrorProcessTimeout, "Process operation timed out"};
        else if (streams.overflow) failure = Error{kErrorProcessOutputLimit, "Process output exceeded max_output_bytes"};
        else if (streams.error != ERROR_SUCCESS) failure = Error{static_cast<int>(streams.error.load()), "Cannot read process output"};
        if (failure) break;
        const auto status = ::WaitForSingleObject(process.get(), 50);
        if (status == WAIT_OBJECT_0) break;
        if (status == WAIT_FAILED) failure = Error{static_cast<int>(::GetLastError()), "Cannot wait for process"};
    }
    ::TerminateJobObject(job.get(), 1);  // также при нормальном выходе лидера
    threads.clear();
    ::WaitForSingleObject(process.get(), INFINITE);
    if (failure) return *failure;
    if (streams.overflow) return Error{kErrorProcessOutputLimit, "Process output exceeded max_output_bytes"};
    if (streams.error != ERROR_SUCCESS) return Error{static_cast<int>(streams.error.load()), "Cannot read process output"};
    DWORD exit_code = 0;
    if (!::GetExitCodeProcess(process.get(), &exit_code)) return Error{static_cast<int>(::GetLastError()), "Cannot read process exit code"};
    return ProcessOutput{static_cast<int>(exit_code), std::move(streams.out), std::move(streams.err)};
}
int run_process_launcher(int argc, char* const* argv) { (void)argc; (void)argv; return 125; }
}  // namespace b3ed::platform
