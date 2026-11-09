// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <chrono>
#include <stop_token>
#include <string>
#include <thread>

#include "platform/process.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::platform;

#ifndef _WIN32
TEST_CASE("process: output, exit code, stdin, environment, working directory") {
    auto r = run_process({.argv = {"sh", "-c", "echo out; echo err >&2; exit 3"}});
    REQUIRE(r);
    CHECK(r->out == "out\n");
    CHECK(r->err == "err\n");
    CHECK(r->exit_code == 3);

    auto cat = run_process({.argv = {"cat"}}, "hello\nworld");
    REQUIRE(cat);
    CHECK(cat->out == "hello\nworld");
    CHECK(cat->exit_code == 0);

    // Аргументы — как есть, без оболочки: кавычки и $ не интерпретируются.
    auto echo = run_process({.argv = {"printf", "%s|", "a b", "$HOME", "'q'"}});
    REQUIRE(echo);
    CHECK(echo->out == "a b|$HOME|'q'|");

    test::TempDir dir;
    auto env = run_process({.argv = {"sh", "-c", "echo $B3ED_TEST_VAR; pwd"}, .cwd = dir.path(),
                            .env = {{"B3ED_TEST_VAR", "42"}}});
    REQUIRE(env);
    CHECK(env->out == "42\n" + std::filesystem::canonical(dir.path()).string() + "\n");
}

TEST_CASE("process: large input and output do not deadlock, limits, cancel, missing program") {
    // Больше буфера канала в обе стороны одновременно.
    const std::string big(3 << 20, 'x');
    auto r = run_process({.argv = {"sh", "-c", "cat; cat /dev/null >&2"}}, big);
    REQUIRE(r);
    CHECK(r->out.size() == big.size());

    auto limited = run_process({.argv = {"sh", "-c", "head -c 100000 /dev/zero"}}, {}, {}, 1000);
    REQUIRE_FALSE(limited);

    auto missing = run_process({.argv = {"b3ed-no-such-program"}});
    REQUIRE_FALSE(missing);
    CHECK(missing.error().code == kErrorNotFound);

    std::stop_source stop;
    const auto t0 = std::chrono::steady_clock::now();
    std::jthread canceller([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        stop.request_stop();
    });
    auto cancelled = run_process({.argv = {"sleep", "10"}}, {}, stop.get_token());
    REQUIRE_FALSE(cancelled);
    CHECK(cancelled.error().code == kErrorCancelled);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3));

    // Процесс не читает stdin и выходит — запись в закрытый канал не убивает нас (SIGPIPE).
    auto ignored = run_process({.argv = {"true"}}, big);
    REQUIRE(ignored);
    CHECK(ignored->exit_code == 0);
}
#endif
