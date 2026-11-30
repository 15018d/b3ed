// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Только e2e/Linux: задержка read выбранного файла временного проекта.
// Проверяет живой UI, отмену и гонки при открытии/перечитывании.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static ssize_t (*original_read)(int, void*, size_t);
static pthread_once_t initialize = PTHREAD_ONCE_INIT;
static void resolve_read(void) {
    original_read = (ssize_t (*)(int, void*, size_t))dlsym(RTLD_NEXT, "read");
}
ssize_t read(int fd, void* bytes, size_t size) {
    pthread_once(&initialize, resolve_read);
    if (!original_read) {
        errno = ENOSYS;
        return -1;
    }
    const char* target = getenv("B3ED_E2E_READ_TARGET");
    const char* control = getenv("B3ED_E2E_READ_CONTROL");
    char descriptor[64], path[PATH_MAX];
    snprintf(descriptor, sizeof(descriptor), "/proc/self/fd/%d", fd);
    const ssize_t length = readlink(descriptor, path, sizeof(path) - 1);
    if (!target || !control || length <= 0) return original_read(fd, bytes, size);
    path[length] = '\0';
    if (strcmp(path, target) != 0) return original_read(fd, bytes, size);
    char held[PATH_MAX], entered[PATH_MAX], failed[PATH_MAX];
    if (snprintf(held, sizeof(held), "%s.hold", control) >= (int)sizeof(held) ||
        snprintf(entered, sizeof(entered), "%s.entered", control) >= (int)sizeof(entered) ||
        snprintf(failed, sizeof(failed), "%s.fail", control) >= (int)sizeof(failed))
        return original_read(fd, bytes, size);
    if (access(held, F_OK) == 0) {
        const int marker = open(entered, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
        if (marker >= 0) close(marker);
        int attempts = 0;
        const struct timespec pause = {0, 10000000};
        while (access(held, F_OK) == 0 && attempts++ < 1000) nanosleep(&pause, NULL);
        if (access(held, F_OK) == 0) {
            errno = ETIMEDOUT;
            return -1;
        }
    }
    if (access(failed, F_OK) == 0) {
        errno = EIO;
        return -1;
    }
    return original_read(fd, bytes, size);
}
