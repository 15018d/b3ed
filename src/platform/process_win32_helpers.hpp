// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Общие правила argv/окружения для CreateProcessW: Process и ConPTY.
#include "platform/fs.hpp"
#include "platform/process.hpp"
#include <array>
#include <cstddef>
namespace b3ed::platform::win32 {
// Все запускатели наследуют только свои stdio. Общая блокировка вокруг
// CreateProcess здесь не нужна: медленный запуск не удерживает соседние операции.
class ProcessStartup {
public:
    ProcessStartup() = default;
    ProcessStartup(const ProcessStartup&) = delete;
    ProcessStartup& operator=(const ProcessStartup&) = delete;
    ProcessStartup(ProcessStartup&&) = delete;
    ProcessStartup& operator=(ProcessStartup&&) = delete;
    ~ProcessStartup() { if (attributes_) ::DeleteProcThreadAttributeList(attributes_); }
    Status initialize(HANDLE input, HANDLE output, HANDLE error, HANDLE job = nullptr) {
        handles_ = {input, output, error}; jobs_ = {job};
        SIZE_T size = 0;
        const DWORD count = job ? 2 : 1;
        ::InitializeProcThreadAttributeList(nullptr, count, 0, &size);
        storage_.resize(size);
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.data());
        if (!::InitializeProcThreadAttributeList(attributes, count, 0, &size))
            return Error{static_cast<int>(::GetLastError()), "Cannot initialize process attributes"};
        attributes_ = attributes;
        if (!::UpdateProcThreadAttribute(attributes_, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            handles_.data(), sizeof(handles_), nullptr, nullptr))
            return Error{static_cast<int>(::GetLastError()), "Cannot set process handle list"};
        if (job && !::UpdateProcThreadAttribute(attributes_, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
            jobs_.data(), sizeof(jobs_), nullptr, nullptr))
            return Error{static_cast<int>(::GetLastError()), "Cannot set process job list"};
        startup_.StartupInfo.cb = sizeof(startup_);
        startup_.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup_.StartupInfo.hStdInput = input; startup_.StartupInfo.hStdOutput = output; startup_.StartupInfo.hStdError = error;
        startup_.lpAttributeList = attributes_; return {};
    }
    STARTUPINFOW* info() { return &startup_.StartupInfo; }
private:
    std::array<HANDLE, 3> handles_{};
    std::array<HANDLE, 1> jobs_{};
    std::vector<std::byte> storage_;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes_ = nullptr;
    STARTUPINFOEXW startup_{};
};
inline std::wstring widen(std::string_view s) {
    return fs::from_utf8(s).wstring();
}

// Аргумент командной строки по правилам CommandLineToArgvW / CRT.
inline void append_quoted(std::wstring& cmd, const std::wstring& arg) {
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

inline std::wstring command_line(const ProcessOptions& options) {
    std::wstring cmd;
    for (const std::string& a : options.argv) {
        if (!cmd.empty()) cmd.push_back(L' ');
        append_quoted(cmd, widen(a));
    }
    return cmd;
}

// Окружение: унаследованное + замены (блок "A=1\0B=2\0\0"); пусто — унаследовать как есть.
inline std::wstring environment_block(const ProcessOptions& options) {
    std::wstring env_block;
    if (options.env.empty()) return env_block;
    if (LPWCH env = ::GetEnvironmentStringsW()) {
        for (const wchar_t* p = env; *p; p += wcslen(p) + 1) {
            const std::wstring entry(p);
            const std::wstring name = entry.substr(0, entry.find(L'=', 1));
            bool replaced = false;
            for (const auto& kv : options.env)
                replaced |= _wcsicmp(widen(kv.first).c_str(), name.c_str()) == 0;
            if (!replaced) env_block += entry + L'\0';
        }
        ::FreeEnvironmentStringsW(env);
    }
    for (const auto& [name, value] : options.env)
        env_block += widen(name) + L'=' + widen(value) + L'\0';
    env_block.push_back(L'\0');
    return env_block;
}

}  // namespace b3ed::platform::win32
