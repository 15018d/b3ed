// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Общие правила argv/окружения для CreateProcessW: Process и ConPTY.
#include "platform/fs.hpp"
#include "platform/process.hpp"
namespace b3ed::platform::win32 {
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
