// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Проверочный запуск для CI: запрещает соединения и отправку сообщений в процессе
// и его потомках. Сокеты оставлены для проверки возможностей ОС при конфигурации.
// Это инструмент проверки сборки Linux, не изоляция недоверенных программ.
#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifdef __x86_64__
#define B3ED_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define B3ED_AUDIT_ARCH AUDIT_ARCH_AARCH64
#else
#error "The offline build launcher supports Linux x86_64 and aarch64"
#endif

#define DENY_SYSCALL(nr) \
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 1), \
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENETUNREACH)

int main(int argc, char **argv) {
    if (argc < 2) {
        fputs("usage: no-network <command> [args...]\n", stderr);
        return 2;
    }
    struct sock_filter instructions[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, B3ED_AUDIT_ARCH, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        DENY_SYSCALL(__NR_connect),
        DENY_SYSCALL(__NR_sendto),
        DENY_SYSCALL(__NR_sendmsg),
        DENY_SYSCALL(__NR_sendmmsg),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    const struct sock_fprog program = {
        .len = (unsigned short)(sizeof instructions / sizeof instructions[0]),
        .filter = instructions,
    };
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
        prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) != 0) {
        perror("Cannot disable network for the offline build");
        return 1;
    }
    execvp(argv[1], &argv[1]);
    perror("Cannot start the offline command");
    return 127;
}
