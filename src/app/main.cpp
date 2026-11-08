// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <cstdio>
#include <span>
#include <string_view>

int main(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    if (args.size() > 1 && std::string_view(args[1]) == "--version") {
        std::fputs("b3ed " B3ED_VERSION "\n", stdout);
        return 0;
    }
    // Фаза 2: здесь появится окно SDL3 и главный цикл.
    std::fputs("b3ed " B3ED_VERSION " — GUI пока не реализован (см. docs/ROADMAP.md)\n", stdout);
    return 0;
}
