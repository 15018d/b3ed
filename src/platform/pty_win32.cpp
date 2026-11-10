// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <format>

#include "platform/process_win32_helpers.hpp"
#include "platform/pty.hpp"

namespace b3ed::platform {
namespace {
struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    void reset(HANDLE h = nullptr) {
        if (value && value != INVALID_HANDLE_VALUE) ::CloseHandle(value);
        value = h;
    }
};
Error error(std::string text) {
    return {static_cast<int>(::GetLastError()), std::move(text)};
}
Status input_pipe(Handle& writer, Handle& reader) {
    static std::atomic<unsigned long> serial{0};
    const auto name =
        std::format(L"\\\\.\\pipe\\b3ed-pty-{}-{}", ::GetCurrentProcessId(), ++serial);
    writer.reset(::CreateNamedPipeW(
        name.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, nullptr));
    if (writer.value == INVALID_HANDLE_VALUE) return error("Cannot create terminal input pipe");
    reader.reset(::CreateFileW(name.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    if (reader.value == INVALID_HANDLE_VALUE) return error("Cannot connect terminal input pipe");
    Handle event(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.value) return error("Cannot create terminal pipe event");
    OVERLAPPED operation{};
    operation.hEvent = event.value;
    if (!::ConnectNamedPipe(writer.value, &operation)) {
        const DWORD code = ::GetLastError();
        if (code == ERROR_IO_PENDING) {
            DWORD ignored = 0;
            if (!::GetOverlappedResult(writer.value, &operation, &ignored, TRUE))
                return error("Cannot connect terminal pipe");
        } else if (code != ERROR_PIPE_CONNECTED)
            return error("Cannot connect terminal pipe");
    }
    return {};
}
}  // namespace
struct Pty::Impl {
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    Handle input;
    Handle output;
    Handle process;
    Handle job;
    HPCON console = nullptr;
    // Загружаем API динамически: на старой Windows — понятная ошибка при открытии,
    // редактор продолжает запускаться и без ConPTY.
    decltype(&::CreatePseudoConsole) create = nullptr;
    decltype(&::ResizePseudoConsole) resize = nullptr;
    decltype(&::ClosePseudoConsole) close = nullptr;
    ~Impl() {
        if (console && close) close(console);
    }
};
Pty::Pty(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Pty::~Pty() {
    terminate();
}
Result<std::unique_ptr<Pty>> Pty::start(const ProcessOptions& options, int rows, int columns) {
    if (options.argv.empty() || rows < 1 || columns < 1 || rows > 500 || columns > 1000)
        return Error{0, "Invalid terminal dimensions or command"};
    auto impl = std::make_unique<Impl>();
    const HMODULE kernel = ::GetModuleHandleW(L"kernel32.dll");
    impl->create =
        std::bit_cast<decltype(impl->create)>(::GetProcAddress(kernel, "CreatePseudoConsole"));
    impl->resize =
        std::bit_cast<decltype(impl->resize)>(::GetProcAddress(kernel, "ResizePseudoConsole"));
    impl->close =
        std::bit_cast<decltype(impl->close)>(::GetProcAddress(kernel, "ClosePseudoConsole"));
    if (!impl->create || !impl->resize || !impl->close)
        return Error{0, "Terminal requires Windows 10 version 1809 or later"};
    Handle input_child, output_child;
    if (const auto status = input_pipe(impl->input, input_child); !status) return status.error();
    if (!::CreatePipe(&impl->output.value, &output_child.value, nullptr, 0))
        return error("Cannot create terminal output pipe");
    const COORD size{static_cast<SHORT>(columns), static_cast<SHORT>(rows)};
    const HRESULT created =
        impl->create(size, input_child.value, output_child.value, 0, &impl->console);
    if (FAILED(created)) return Error{static_cast<int>(created), "Cannot create ConPTY"};
    // Канал уже принадлежит ConPTY. Закрываем наши копии, чтобы EOF не зависел от них.
    input_child.reset();
    output_child.reset();
    SIZE_T attribute_size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
    std::vector<unsigned char> attributes(attribute_size);
    auto* attribute_list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    if (!::InitializeProcThreadAttributeList(attribute_list, 1, 0, &attribute_size))
        return error("Cannot prepare terminal attributes");
    const bool updated =
        ::UpdateProcThreadAttribute(attribute_list, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                    impl->console, sizeof(HPCON), nullptr, nullptr) != FALSE;
    if (!updated) {
        ::DeleteProcThreadAttributeList(attribute_list);
        return error("Cannot attach ConPTY");
    }
    impl->job.reset(::CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!impl->job.value ||
        !::SetInformationJobObject(impl->job.value, JobObjectExtendedLimitInformation, &limits,
                                   sizeof limits)) {
        ::DeleteProcThreadAttributeList(attribute_list);
        return error("Cannot prepare terminal process job");
    }
    auto command = win32::command_line(options);
    auto environment = win32::environment_block(options);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.lpAttributeList = attribute_list;
    PROCESS_INFORMATION process{};
    const BOOL ok = ::CreateProcessW(
        nullptr, command.data(), nullptr, nullptr, FALSE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
        environment.empty() ? nullptr : environment.data(),
        options.cwd.empty() ? nullptr : options.cwd.c_str(), &startup.StartupInfo, &process);
    const DWORD launch_error = ::GetLastError();
    ::DeleteProcThreadAttributeList(attribute_list);
    if (!ok) return Error{static_cast<int>(launch_error), "Cannot start terminal shell"};
    impl->process.reset(process.hProcess);
    Handle thread(process.hThread);
    if (!::AssignProcessToJobObject(impl->job.value, impl->process.value)) {
        ::TerminateProcess(impl->process.value, 1);
        return error("Cannot attach terminal process job");
    }
    if (::ResumeThread(thread.value) == static_cast<DWORD>(-1)) {
        ::TerminateJobObject(impl->job.value, 1);
        return error("Cannot start terminal process thread");
    }
    return std::unique_ptr<Pty>(new Pty(std::move(impl)));
}
Result<std::size_t> Pty::read(std::span<char> buffer, const std::stop_token& stop) {
    (void)stop;
    // Читатель живёт до EOF, включая финальные кадры ClosePseudoConsole. Выход
    // по stop раньше закрытия ConPTY мог бы заблокировать его деструктор.
    DWORD count = 0;
    if (::ReadFile(impl_->output.value, buffer.data(), static_cast<DWORD>(buffer.size()), &count,
                   nullptr))
        return static_cast<std::size_t>(count);
    const DWORD code = ::GetLastError();
    if (code == ERROR_BROKEN_PIPE || code == ERROR_NO_DATA) return std::size_t{0};
    return Error{static_cast<int>(code), "Cannot read ConPTY"};
}
Status Pty::write(std::string_view bytes, const std::stop_token& stop) {
    Handle event(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.value) return error("Cannot create terminal write event");
    const std::stop_callback cancelled(stop, [&] { ::SetEvent(event.value); });
    while (!bytes.empty() && !stop.stop_requested()) {
        ::ResetEvent(event.value);
        OVERLAPPED operation{};
        operation.hEvent = event.value;
        DWORD count = 0;
        const DWORD size = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 65536));
        if (!::WriteFile(impl_->input.value, bytes.data(), size, &count, &operation)) {
            if (::GetLastError() != ERROR_IO_PENDING) return error("Cannot write ConPTY");
            // Ожидание прерывается stop_callback без опроса и нагрузки в простое.
            if (!stop.stop_requested()) ::WaitForSingleObject(event.value, INFINITE);
            if (stop.stop_requested()) ::CancelIoEx(impl_->input.value, &operation);
            if (!::GetOverlappedResult(impl_->input.value, &operation, &count, TRUE)) {
                if (stop.stop_requested()) return Error{kErrorCancelled, "Terminal closed"};
                return error("Cannot complete terminal write");
            }
        }
        if (count == 0) return Error{0, "Terminal input closed"};
        bytes.remove_prefix(count);
    }
    return stop.stop_requested() ? Status(Error{kErrorCancelled, "Terminal closed"}) : Status{};
}
Status Pty::resize(int rows, int columns) {
    const COORD size{static_cast<SHORT>(std::clamp(columns, 1, 1000)),
                     static_cast<SHORT>(std::clamp(rows, 1, 500))};
    const HRESULT result = impl_->resize(impl_->console, size);
    return FAILED(result) ? Status(Error{static_cast<int>(result), "Cannot resize ConPTY"})
                          : Status{};
}
void Pty::terminate() {
    if (impl_->job.value) ::TerminateJobObject(impl_->job.value, 1);
    if (impl_->console) impl_->close(std::exchange(impl_->console, nullptr));
}
int Pty::wait() {
    if (!impl_->process.value) return -1;
    ::WaitForSingleObject(impl_->process.value, INFINITE);
    DWORD code = 0;
    return ::GetExitCodeProcess(impl_->process.value, &code) ? static_cast<int>(code) : -1;
}
ProcessOptions default_terminal_options(const std::filesystem::path& cwd) {
    ProcessOptions options;
    wchar_t command[MAX_PATH]{};
    const DWORD size = ::GetEnvironmentVariableW(L"COMSPEC", command, MAX_PATH);
    options.argv = {size > 0 && size < MAX_PATH ? fs::to_utf8(command) : "cmd.exe"};
    options.cwd = cwd;
    options.env = {
        {"TERM", "xterm-256color"}, {"COLORTERM", "truecolor"}, {"TERM_PROGRAM", "b3ed"}};
    return options;
}
}  // namespace b3ed::platform
