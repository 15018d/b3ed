// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <format>
#include <string>
#include <thread>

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

}  // namespace

Result<ProcessOutput> run_process(const ProcessOptions& options, std::string_view input, const std::stop_token& stop,
                                  std::size_t output_limit) {
    if (options.argv.empty()) return Error{0, "run_process: no program"};
    Handle in_ours, in_child, out_ours, out_child, err_ours, err_child;
    if (!make_pipe(in_ours, in_child, true) || !make_pipe(out_ours, out_child, false) ||
        !make_pipe(err_ours, err_child, false))
        return Error{static_cast<int>(::GetLastError()), "cannot create a pipe"};

    std::wstring cmd;
    for (const std::string& a : options.argv) {
        if (!cmd.empty()) cmd.push_back(L' ');
        append_quoted(cmd, widen(a));
    }
    // Окружение: унаследованное + замены (блок "A=1\0B=2\0\0").
    std::wstring env_block;
    if (!options.env.empty()) {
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
    }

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

}  // namespace b3ed::platform
