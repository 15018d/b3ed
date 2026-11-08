// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <string>

#include "core/log.hpp"

TEST_CASE("log: level filter and custom sink") {
    std::string got;
    b3ed::log::set_sink([&](b3ed::log::Level, std::string_view, int, std::string_view msg) {
        got += msg;
        got += ';';
    });
    const auto old = b3ed::log::level();
    b3ed::log::set_level(b3ed::log::Level::Info);
    B3ED_DEBUG("hidden {}", 1);
    B3ED_INFO("shown {}", 2);
    B3ED_ERROR("{}+{}", "a", 3);
    b3ed::log::set_sink({});
    b3ed::log::set_level(old);
    CHECK(got == "shown 2;a+3;");
}

TEST_CASE("log: parse level names") {
    using b3ed::log::Level;
    CHECK(b3ed::log::parse_level("debug") == Level::Debug);
    CHECK(b3ed::log::parse_level("error") == Level::Error);
    CHECK_FALSE(b3ed::log::parse_level("loud"));
    CHECK_FALSE(b3ed::log::parse_level(""));
}
