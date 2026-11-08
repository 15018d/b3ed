// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <cstdio>
#include <cstring>

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--version") == 0) {
        std::printf("b3ed %s\n", B3ED_VERSION);
        return 0;
    }
    // Фаза 2: здесь появится окно SDL3 и главный цикл.
    std::printf("b3ed %s — GUI пока не реализован (см. docs/ROADMAP.md)\n", B3ED_VERSION);
    return 0;
}
