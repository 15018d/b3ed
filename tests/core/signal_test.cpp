// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <memory>
#include <optional>
#include <vector>

#include "core/signal.hpp"

using namespace b3ed;

TEST_CASE("signal: connect, emit, RAII disconnect") {
    Signal<int> sig;
    std::vector<int> got;
    {
        Connection c = sig.connect([&](int v) { got.push_back(v); });
        sig.emit(1);
        CHECK(sig.size() == 1);
    }
    sig.emit(2);
    CHECK(got == std::vector<int>{1});
    CHECK(sig.size() == 0);
}

TEST_CASE("signal: disconnect inside emit, connect inside emit") {
    Signal<> sig;
    int a = 0, b = 0, late = 0;
    Connection ca, cb, clate;
    ca = sig.connect([&] {
        ++a;
        cb.disconnect();  // b ещё не вызван в этом emit — и не должен быть
        if (!clate.connected()) clate = sig.connect([&] { ++late; });
    });
    cb = sig.connect([&] { ++b; });
    sig.emit();
    CHECK(a == 1);
    CHECK(b == 0);
    CHECK(late == 0);  // подписанный во время emit — со следующего emit
    sig.emit();
    CHECK(late == 1);
}

TEST_CASE("signal: self-disconnect keeps the running slot alive") {
    Signal<> sig;
    int calls = 0;
    Connection c;
    auto big = std::make_shared<int>(42);
    c = sig.connect([&, big] {
        c.disconnect();  // уничтожает запись слота, пока он выполняется
        calls += *big;   // захваченные данные всё ещё живы
    });
    sig.emit();
    sig.emit();
    CHECK(calls == 42);
}

TEST_CASE("signal: connection may outlive the signal") {
    Connection c;
    {
        Signal<> sig;
        c = sig.connect([] {});
    }
    CHECK(c.connected());
    c.disconnect();  // не падает
    CHECK_FALSE(c.connected());
}

TEST_CASE("signal: moving the signal keeps subscriptions") {
    std::optional<Signal<int>> a{std::in_place};
    int sum = 0;
    Connection c = a->connect([&](int v) { sum += v; });
    Signal<int> b = std::move(*a);
    a.reset();
    b.emit(5);
    CHECK(sum == 5);
    c.disconnect();
    b.emit(5);
    CHECK(sum == 5);
}
