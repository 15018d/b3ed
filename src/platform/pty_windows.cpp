// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Псевдотерминал Windows 10 1809+: ConPTY передаёт UTF-8 и последовательности VT.
#include <algorithm>
#include <array>
#include <atomic>

#include "platform/pty.hpp"
#include "platform/windows.hpp"

namespace b3ed::platform {
namespace {
struct ConsolePipe {
    win::Handle read;
    win::Handle write;
};
Result<ConsolePipe> console_pipe(bool parent_reads) {
    static std::atomic<unsigned long long> next{0};
    const auto name = L"\\\\.\\pipe\\b3ed-console-" + std::to_wstring(GetCurrentProcessId()) +
                      L"-" + std::to_wstring(++next);
    const DWORD access = parent_reads ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND;
    win::Handle parent(CreateNamedPipeW(
        name.c_str(), access | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, nullptr));
    if (!parent) return win::error("Cannot create console pipe");
    win::Handle console(CreateFileW(name.c_str(), parent_reads ? GENERIC_WRITE : GENERIC_READ, 0,
                                    nullptr, OPEN_EXISTING, 0, nullptr));
    if (!console) return win::error("Cannot connect console pipe");
    // Клиент уже подключён; ConnectNamedPipe не должен ставить OVERLAPPED в очередь.
    return parent_reads ? ConsolePipe{std::move(parent), std::move(console)}
                        : ConsolePipe{std::move(console), std::move(parent)};
}
Result<DWORD> transfer(HANDLE pipe, void* bytes, DWORD size, bool writing,
                       const std::stop_token& stop) {
    const win::Handle ready(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    const win::Handle cancelled(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!ready || !cancelled) return win::error("Cannot create terminal I/O event");
    const std::stop_callback cancel(stop, [&] { SetEvent(cancelled.get()); });
    OVERLAPPED overlap{};
    overlap.hEvent = ready.get();
    DWORD count = 0;
    const BOOL complete = writing ? WriteFile(pipe, bytes, size, &count, &overlap)
                                  : ReadFile(pipe, bytes, size, &count, &overlap);
    if (complete) return count;
    const auto code = GetLastError();
    if (!writing && code == ERROR_BROKEN_PIPE) return DWORD{0};
    if (code != ERROR_IO_PENDING) return win::error("Cannot transfer terminal bytes", code);
    const std::array<HANDLE, 2> events{ready.get(), cancelled.get()};
    const auto signalled =
        WaitForMultipleObjects(static_cast<DWORD>(events.size()), events.data(), FALSE, INFINITE);
    if (signalled != WAIT_OBJECT_0) CancelIoEx(pipe, &overlap);
    // Буфер и OVERLAPPED остаются живы до подтверждения завершения/отмены.
    if (GetOverlappedResult(pipe, &overlap, &count, TRUE)) return count;
    const auto failure = GetLastError();
    if (!writing && (failure == ERROR_BROKEN_PIPE || failure == ERROR_OPERATION_ABORTED))
        return DWORD{0};
    if (failure == ERROR_OPERATION_ABORTED)
        return Error{kErrorCancelled, "Terminal input cancelled"};
    return win::error("Cannot complete terminal I/O", failure);
}
}  // namespace
struct Pty::Impl {
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    win::Child child;
    win::Handle input;
    win::Handle output;
    HPCON console = nullptr;
    std::atomic<bool> terminated{false};
    ~Impl() {
        // ClosePseudoConsole может писать последний кадр. Сначала закрываем чтение,
        // иначе закрытие после остановки reader может зависнуть на полном канале.
        output.reset();
        if (console) ClosePseudoConsole(console);
    }
};
Pty::Pty(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Pty::~Pty() {
    terminate();
    WaitForSingleObject(impl_->child.process.get(), INFINITE);
}
Result<std::unique_ptr<Pty>> Pty::start(const ProcessOptions& options, int rows, int columns) {
    if (rows < 1 || rows > 500 || columns < 1 || columns > 1000)
        return Error{0, "Invalid terminal dimensions"};
    auto impl = std::make_unique<Impl>();
    auto input = console_pipe(false);
    if (!input) return input.error();
    auto output = console_pipe(true);
    if (!output) return output.error();
    impl->input = std::move(input->write);
    impl->output = std::move(output->read);
    const HRESULT status =
        CreatePseudoConsole({static_cast<SHORT>(columns), static_cast<SHORT>(rows)},
                            input->read.get(), output->write.get(), 0, &impl->console);
    if (FAILED(status))
        return win::error("Cannot create pseudoconsole", static_cast<DWORD>(status));
    auto child = win::spawn(options, impl->console);
    if (!child) return child.error();
    impl->child = std::move(*child);
    return std::unique_ptr<Pty>(new Pty(std::move(impl)));
}
Result<std::size_t> Pty::read(std::span<char> buffer, const std::stop_token& stop) {
    auto count =
        transfer(impl_->output.get(), buffer.data(),
                 static_cast<DWORD>(std::min<std::size_t>(buffer.size(), MAXDWORD)), false, stop);
    if (!count) return count.error();
    return static_cast<std::size_t>(*count);
}
Status Pty::write(std::string_view bytes, const std::stop_token& stop) {
    while (!bytes.empty()) {
        if (stop.stop_requested()) return Error{kErrorCancelled, "Terminal input cancelled"};
        // Общий I/O helper; WriteFile не изменяет вход.
        auto count =
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            transfer(impl_->input.get(), const_cast<char*>(bytes.data()),
                     static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 65536)), true, stop);
        if (!count) return count.error();
        if (!*count) return Error{0, "Terminal write made no progress"};
        bytes.remove_prefix(*count);
    }
    return {};
}
Status Pty::resize(int rows, int columns) {
    const HRESULT status =
        ResizePseudoConsole(impl_->console, {static_cast<SHORT>(std::clamp(columns, 1, 1000)),
                                             static_cast<SHORT>(std::clamp(rows, 1, 500)),});
    if (FAILED(status)) return win::error("Cannot resize terminal", static_cast<DWORD>(status));
    return {};
}
void Pty::terminate() {
    if (!impl_->terminated.exchange(true)) TerminateJobObject(impl_->child.job.get(), 137);
}
int Pty::wait() {
    if (WaitForSingleObject(impl_->child.process.get(), INFINITE) != WAIT_OBJECT_0) return -1;
    DWORD code = 125;
    GetExitCodeProcess(impl_->child.process.get(), &code);
    return static_cast<int>(code);
}
ProcessOptions default_terminal_options(const std::filesystem::path& cwd) {
    ProcessOptions options;
    const auto shell = win::environment_path(L"COMSPEC");
    options.argv = {shell ? win::utf8(shell->native()) : "cmd.exe"};
    options.cwd = cwd;
    options.env = {
        {"TERM", "xterm-256color"}, {"COLORTERM", "truecolor"}, {"TERM_PROGRAM", "b3ed"},};
    return options;
}
}  // namespace b3ed::platform
