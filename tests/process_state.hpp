// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Жив ли тестовый потомок: kill(pid, 0) не отличает zombie от работающего процесса.
#ifdef __FreeBSD__
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/user.h>

#include <array>
#include <cerrno>
#else
#include <fstream>
#include <string>
#endif
namespace b3ed::test {
inline bool process_running(int pid) {
#ifdef __FreeBSD__
    const std::array mib{CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
    struct kinfo_proc info{};
    auto size = sizeof(info);
    if (::sysctl(mib.data(), static_cast<unsigned>(mib.size()), &info, &size, nullptr, 0) != 0)
        return errno != ESRCH;  // неизвестная ошибка не должна давать ложное прохождение теста
    return size != 0 && info.ki_stat != SZOMB;
#else
    std::ifstream status("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    std::getline(status, line);
    const auto end = line.rfind(')');
    return end != std::string::npos && end + 2 < line.size() && line[end + 2] != 'Z';
#endif
}
}  // namespace b3ed::test
