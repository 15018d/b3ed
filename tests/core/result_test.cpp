// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <string>

#include "core/result.hpp"

using b3ed::Error;
using b3ed::Result;

static Result<int> parse_digit(char c) {
    if (c < '0' || c > '9') return Error{1, std::string("not a digit: ") + c};
    return c - '0';
}

TEST_CASE("result: value and error") {
    auto ok = parse_digit('7');
    REQUIRE(ok);
    CHECK(*ok == 7);

    auto bad = parse_digit('x');
    REQUIRE_FALSE(bad);
    CHECK(bad.error().code == 1);
    CHECK(bad.value_or(-1) == -1);

    b3ed::Status s;
    CHECK(s);
    b3ed::Status f = Error{2, "boom"};
    CHECK_FALSE(f);
    CHECK(f.error().message == "boom");
}
