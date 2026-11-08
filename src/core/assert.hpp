// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// B3ED_ASSERT  — проверка инвариантов, только в debug-сборке.
// B3ED_VERIFY  — проверка, которая остаётся и в release (для дешёвых, но критичных условий).

namespace b3ed::detail {
[[noreturn]] void assert_fail(const char* expr, const char* file, int line, const char* msg);
}

#define B3ED_VERIFY_MSG(cond, msg) \
    ((cond) ? void(0) : ::b3ed::detail::assert_fail(#cond, __FILE__, __LINE__, msg))
#define B3ED_VERIFY(cond) B3ED_VERIFY_MSG(cond, nullptr)

#ifdef NDEBUG
#define B3ED_ASSERT(cond) ((void)0)
#define B3ED_ASSERT_MSG(cond, msg) ((void)0)
#else
#define B3ED_ASSERT(cond) B3ED_VERIFY(cond)
#define B3ED_ASSERT_MSG(cond, msg) B3ED_VERIFY_MSG(cond, msg)
#endif
