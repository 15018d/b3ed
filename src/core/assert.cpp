// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/assert.hpp"

#include <cstdio>
#include <cstdlib>

namespace b3ed::detail {

// fprintf, а не std::format/iostream: на пути аварии нельзя рассчитывать на аллокации.
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)
void assert_fail(const char* expr, const char* file, int line, const char* msg) {
    std::fprintf(stderr, "assertion failed: %s\n  at %s:%d\n", expr, file, line);
    if (msg) std::fprintf(stderr, "  %s\n", msg);
    std::fflush(stderr);
    std::abort();
}
// NOLINTEND(cppcoreguidelines-pro-type-vararg)

}  // namespace b3ed::detail
