// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "core/operation_slot.hpp"
#include <doctest/doctest.h>
#include <latch>
#include <thread>
#include <vector>

using namespace b3ed;

TEST_CASE("operation slots: releasing an owner preserves capacity until its worker finishes") {
    std::atomic<std::size_t> active{0};
    CHECK_FALSE(acquire_operation_slot(active, 0));
    auto owner = acquire_operation_slot(active, 1);
    REQUIRE(owner);
    auto worker = owner;
    owner.reset();
    CHECK_FALSE(acquire_operation_slot(active, 1));
    CHECK(active == 1);
    worker.reset();
    auto next = acquire_operation_slot(active, 1);
    CHECK(next);
    next.reset();
    CHECK(active == 0);
}

TEST_CASE("operation slots: concurrent admission respects capacity and releases every reservation") {
    constexpr std::size_t limit = 3;
    constexpr std::ptrdiff_t threads = 12;
    std::atomic<std::size_t> active{0};
    std::atomic<std::size_t> admitted{0};
    std::latch start{threads};
    std::latch attempted{threads};
    std::latch finish{1};
    std::vector<std::jthread> workers;
    workers.reserve(threads);
    for (std::ptrdiff_t i = 0; i < threads; ++i) {
        workers.emplace_back([&] {
            start.arrive_and_wait();
            const auto slot = acquire_operation_slot(active, limit);
            if (slot) ++admitted;
            attempted.count_down();
            finish.wait();
        });
    }
    attempted.wait();
    CHECK(admitted == limit);
    CHECK(active == limit);
    finish.count_down();
    workers.clear();
    CHECK(active == 0);
    CHECK(acquire_operation_slot(active, limit));
}
