// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Только e2e/Linux: задержка fsync временных файлов в изолированном каталоге.
// Позволяет проверить ввод и гонки до публикации, не замедляя весь редактор.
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

static int (*original_fsync)(int);
static pthread_once_t initialize = PTHREAD_ONCE_INIT;
static void resolve_fsync(void) {
    original_fsync = (int (*)(int))dlsym(RTLD_NEXT, "fsync");
}

int fsync(int fd) {
    pthread_once(&initialize, resolve_fsync);
    if (!original_fsync) {
        errno = ENOSYS;
        return -1;
    }
    const char* root = getenv("B3ED_E2E_SAVE_ROOT");
    const char* control = getenv("B3ED_E2E_SAVE_CONTROL");
    char descriptor[64], path[PATH_MAX];
    snprintf(descriptor, sizeof(descriptor), "/proc/self/fd/%d", fd);
    const ssize_t length = readlink(descriptor, path, sizeof(path) - 1);
    if (!root || !control || length <= 0) return original_fsync(fd);
    path[length] = '\0';
    const size_t root_length = strlen(root);
    const int directory = root_length > 0 && root[root_length - 1] == '/' &&
                          strlen(path) == root_length - 1 &&
                          strncmp(path, root, root_length - 1) == 0;
    if (!directory && (strncmp(path, root, root_length) != 0 || !strstr(path, ".b3ed-")))
        return original_fsync(fd);
    const char* phase = directory ? ".published" : "";
    char held[PATH_MAX], entered[PATH_MAX], failed[PATH_MAX];
    if (snprintf(held, sizeof(held), "%s%s.hold", control, phase) >= (int)sizeof(held) ||
        snprintf(entered, sizeof(entered), "%s%s.entered", control, phase) >=
            (int)sizeof(entered) ||
        snprintf(failed, sizeof(failed), "%s%s.fail", control, phase) >= (int)sizeof(failed))
        return original_fsync(fd);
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
        errno = ENOSPC;
        return -1;
    }
    return original_fsync(fd);
}
