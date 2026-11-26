// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Тесты Linux/FreeBSD: отказ/зависание настоящего getaddrinfo в HTTP-помощнике.
#include <netdb.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <cstdlib>
#include <cstring>

extern "C" int getaddrinfo(const char* name, const char* service, const addrinfo* hints, addrinfo** result) {
    if (name && std::strcmp(name, "dns-failure.test") == 0) return EAI_NONAME;
    if (name && std::strcmp(name, "dns-wait.test") == 0) {
        if (const auto* path = std::getenv("B3ED_HTTP_DNS_MARKER")) {
            const int descriptor = open(path, O_WRONLY | O_CREAT, 0600);
            if (descriptor >= 0) close(descriptor);
        }
        for (;;) pause();
    }
    const auto original = reinterpret_cast<decltype(&getaddrinfo)>(dlsym(RTLD_NEXT, "getaddrinfo"));
    return original ? original(name, service, hints, result) : EAI_FAIL;
}

extern "C" int connect(int descriptor, const sockaddr* address, socklen_t size) {
    if (const auto* path = std::getenv("B3ED_HTTP_CONNECT_MARKER")) {
        const int marker = open(path, O_WRONLY | O_CREAT, 0600);
        if (marker >= 0) close(marker);
        for (;;) pause();
    }
    const auto original = reinterpret_cast<decltype(&connect)>(dlsym(RTLD_NEXT, "connect"));
    return original ? original(descriptor, address, size) : -1;
}
