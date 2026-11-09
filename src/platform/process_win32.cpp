// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <format>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "platform/fs.hpp"
#include "platform/process.hpp"

namespace b3ed::platform {
namespace {

std::wstring widen(std::string_view s) { return fs::from_utf8(s).wstring(); }

// Аргумент командной строки по правилам CommandLineToArgvW / CRT.
void append_quoted(std::wstring& cmd, const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        cmd += arg;
        return;
    }
    cmd.push_back(L'"');
    for (std::size_t i = 0;; ++i) {
        std::size_t slashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++i;
            ++slashes;
        }
        if (i == arg.size()) {
            cmd.append(slashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"') {
            cmd.append((slashes * 2) + 1, L'\\');
        } else {
            cmd.append(slashes, L'\\');
        }
        cmd.push_back(arg[i]);
    }
    cmd.push_back(L'"');
}

struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE v) : h(v) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    void reset() {
        if (h && h != INVALID_HANDLE_VALUE) ::CloseHandle(h);
        h = nullptr;
    }
};

// Канал: наш конец — не наследуется, конец потомка — наследуется.
bool make_pipe(Handle& ours, Handle& theirs, bool child_reads) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE r = nullptr;
    HANDLE w = nullptr;
    if (!::CreatePipe(&r, &w, &sa, 0)) return false;
    ours.h = child_reads ? w : r;
    theirs.h = child_reads ? r : w;
    ::SetHandleInformation(ours.h, HANDLE_FLAG_INHERIT, 0);
    return true;
}

void drain(HANDLE h, std::string& sink) {
    char buf[65536];
    DWORD n = 0;
    while (::ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0) sink.append(buf, n);
}

std::wstring command_line(const ProcessOptions& options) {
    std::wstring cmd;
    for (const std::string& a : options.argv) {
        if (!cmd.empty()) cmd.push_back(L' ');
        append_quoted(cmd, widen(a));
    }
    return cmd;
}

// Окружение: унаследованное + замены (блок "A=1\0B=2\0\0"); пусто — унаследовать как есть.
std::wstring environment_block(const ProcessOptions& options) {
    std::wstring env_block;
    if (options.env.empty()) return env_block;
    if (LPWCH env = ::GetEnvironmentStringsW()) {
        for (const wchar_t* p = env; *p; p += wcslen(p) + 1) {
            const std::wstring entry(p);
            const std::wstring name = entry.substr(0, entry.find(L'=', 1));
            bool replaced = false;
            for (const auto& kv : options.env) replaced |= _wcsicmp(widen(kv.first).c_str(), name.c_str()) == 0;
            if (!replaced) env_block += entry + L'\0';
        }
        ::FreeEnvironmentStringsW(env);
    }
    for (const auto& [name, value] : options.env) env_block += widen(name) + L'=' + widen(value) + L'\0';
    env_block.push_back(L'\0');
    return env_block;
}

}  // namespace

Result<ProcessOutput> run_process(const ProcessOptions& options, std::string_view input, const std::stop_token& stop,
                                  std::size_t output_limit) {
    if (options.argv.empty()) return Error{0, "run_process: no program"};
    Handle in_ours, in_child, out_ours, out_child, err_ours, err_child;
    if (!make_pipe(in_ours, in_child, true) || !make_pipe(out_ours, out_child, false) ||
        !make_pipe(err_ours, err_child, false))
        return Error{static_cast<int>(::GetLastError()), "cannot create a pipe"};

    std::wstring cmd = command_line(options);
    std::wstring env_block = environment_block(options);

    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_child.h;
    si.hStdOutput = out_child.h;
    si.hStdError = err_child.h;
    PROCESS_INFORMATION pi{};
    const std::wstring cwd = options.cwd.wstring();
    if (!::CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                          env_block.empty() ? nullptr : env_block.data(), cwd.empty() ? nullptr : cwd.c_str(), &si, &pi)) {
        const DWORD e = ::GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
            return Error{kErrorNotFound, std::format("'{}' is not installed (not found in PATH)", options.argv[0])};
        return Error{static_cast<int>(e), std::format("cannot run '{}' (error {})", options.argv[0], e)};
    }
    Handle process(pi.hProcess);
    Handle thread(pi.hThread);
    in_child.reset();
    out_child.reset();
    err_child.reset();

    ProcessOutput result;
    {
        // Каналы — в своих потоках: процесс не повиснет на заполненном stdout/stderr или stdin.
        std::jthread writer([h = in_ours.h, input] {
            std::string_view rest = input;
            DWORD n = 0;
            while (!rest.empty() && ::WriteFile(h, rest.data(), static_cast<DWORD>(std::min<std::size_t>(rest.size(), 1 << 20)), &n, nullptr))
                rest.remove_prefix(n);
            ::CloseHandle(h);
        });
        in_ours.h = nullptr;  // закроет писатель
        std::jthread err_reader([h = err_ours.h, &result] { drain(h, result.err); });
        std::jthread out_reader([h = out_ours.h, &result] { drain(h, result.out); });
        for (;;) {
            if (::WaitForSingleObject(process.h, 50) == WAIT_OBJECT_0) break;
            // Размер читается без синхронизации: только оценка для предела.
            if (stop.stop_requested()) {
                ::TerminateProcess(process.h, 1);
                break;
            }
        }
    }
    if (stop.stop_requested()) return Error{kErrorCancelled, "cancelled"};
    if (result.out.size() + result.err.size() > output_limit)
        return Error{0, std::format("'{}': output is larger than {} bytes", options.argv[0], output_limit)};
    DWORD code = 0;
    ::GetExitCodeProcess(process.h, &code);
    result.exit_code = static_cast<int>(code);
    return result;
}

// --------------------------------------------------------------------- Process

struct Process::Impl {
    HANDLE process = nullptr;
    HANDLE in = nullptr;
    std::mutex write_mutex;
    std::atomic<bool> running{true};
    std::atomic<int> open_outputs{2};
    Exit on_exit;
    std::jthread out_reader;
    std::jthread err_reader;

    void read_loop(HANDLE h, const Output& sink) {
        char buf[65536];
        DWORD n = 0;
        while (::ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0)
            if (sink) sink(std::string_view(buf, n));
        ::CloseHandle(h);
        if (open_outputs.fetch_sub(1) == 1) {
            ::WaitForSingleObject(process, INFINITE);
            DWORD code = 0;
            ::GetExitCodeProcess(process, &code);
            running = false;
            if (on_exit) on_exit(static_cast<int>(code));
        }
    }
};

Result<std::unique_ptr<Process>> Process::start(const ProcessOptions& options, Output on_stdout, Output on_stderr,
                                                Exit on_exit) {
    if (options.argv.empty()) return Error{0, "no program to run"};
    Handle in_ours, in_child, out_ours, out_child, err_ours, err_child;
    if (!make_pipe(in_ours, in_child, true) || !make_pipe(out_ours, out_child, false) ||
        !make_pipe(err_ours, err_child, false))
        return Error{static_cast<int>(::GetLastError()), "cannot create a pipe"};
    std::wstring cmd = command_line(options);
    std::wstring env_block = environment_block(options);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_child.h;
    si.hStdOutput = out_child.h;
    si.hStdError = err_child.h;
    PROCESS_INFORMATION pi{};
    const std::wstring cwd = options.cwd.wstring();
    if (!::CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                          env_block.empty() ? nullptr : env_block.data(), cwd.empty() ? nullptr : cwd.c_str(), &si, &pi)) {
        const DWORD e = ::GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
            return Error{kErrorNotFound, std::format("'{}' is not installed (not found in PATH)", options.argv[0])};
        return Error{static_cast<int>(e), std::format("cannot run '{}' (error {})", options.argv[0], e)};
    }
    ::CloseHandle(pi.hThread);
    auto impl = std::make_unique<Impl>();
    impl->process = pi.hProcess;
    impl->in = std::exchange(in_ours.h, nullptr);
    impl->on_exit = std::move(on_exit);
    Impl* raw = impl.get();
    raw->out_reader = std::jthread([raw, h = std::exchange(out_ours.h, nullptr), sink = std::move(on_stdout)] { raw->read_loop(h, sink); });
    raw->err_reader = std::jthread([raw, h = std::exchange(err_ours.h, nullptr), sink = std::move(on_stderr)] { raw->read_loop(h, sink); });
    return std::unique_ptr<Process>(new Process(std::move(impl)));
}

Process::Process(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Process::~Process() {
    kill();  // каналы закроются — потоки чтения закончатся
    impl_->out_reader = {};
    impl_->err_reader = {};
    close_stdin();
    if (impl_->process) ::CloseHandle(impl_->process);
}

Status Process::write(std::string_view data) {
    const std::scoped_lock lock(impl_->write_mutex);
    if (!impl_->in) return Error{0, "the process input is closed"};
    while (!data.empty()) {
        DWORD n = 0;
        if (!::WriteFile(impl_->in, data.data(), static_cast<DWORD>(std::min<std::size_t>(data.size(), 1 << 20)), &n, nullptr))
            return Error{static_cast<int>(::GetLastError()), "cannot write to the process"};
        data.remove_prefix(n);
    }
    return {};
}

void Process::close_stdin() {
    const std::scoped_lock lock(impl_->write_mutex);
    if (impl_->in) ::CloseHandle(std::exchange(impl_->in, nullptr));
}

void Process::kill() {
    if (impl_->running) ::TerminateProcess(impl_->process, 1);
}

bool Process::running() const { return impl_->running; }

std::optional<std::filesystem::path> find_executable(std::string_view name) {
    const std::wstring wname = widen(name);
    std::wstring exts = L".EXE;.CMD;.BAT;.COM";
    if (const DWORD n = ::GetEnvironmentVariableW(L"PATHEXT", nullptr, 0); n > 0) {
        exts.assign(n, L'\0');
        exts.resize(::GetEnvironmentVariableW(L"PATHEXT", exts.data(), n));
    }
    std::vector<std::wstring> candidates{wname};
    for (std::size_t start = 0; start <= exts.size();) {
        const std::size_t semi = exts.find(L';', start);
        const std::wstring ext = exts.substr(start, semi == std::wstring::npos ? std::wstring::npos : semi - start);
        if (!ext.empty()) candidates.push_back(wname + ext);
        if (semi == std::wstring::npos) break;
        start = semi + 1;
    }
    for (const std::wstring& c : candidates) {
        wchar_t buf[MAX_PATH];
        if (::SearchPathW(nullptr, c.c_str(), nullptr, MAX_PATH, buf, nullptr) > 0) return std::filesystem::path(buf);
    }
    return std::nullopt;
}

}  // namespace b3ed::platform
