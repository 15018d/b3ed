// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Жив ли тестовый потомок: kill(pid, 0) не отличает zombie от работающего процесса.
#include <fstream>
#include <string>
#ifdef _WIN32
#include "platform/windows.hpp"
#endif
namespace b3ed::test {
inline bool process_running(int pid) {
#ifdef _WIN32
    const platform::win::Handle process(OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
    return process && WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT;
#else
    std::ifstream status("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    std::getline(status, line);
    const auto end = line.rfind(')');
    return end != std::string::npos && end + 2 < line.size() && line[end + 2] != 'Z';
#endif
}
}  // namespace b3ed::test
