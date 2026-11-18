// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "platform/process.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::platform;

#ifndef _WIN32
TEST_CASE("process: background ownership bounds abandoned work and releases capacity after cancellation") {
    std::vector<std::unique_ptr<BackgroundProcess>> running;
    const auto fill_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (running.size() < BackgroundProcess::kLimit && std::chrono::steady_clock::now() < fill_deadline) {
        auto process = BackgroundProcess::start({.argv = {"sleep", "30"}}, nullptr, nullptr, nullptr);
        if (process) running.push_back(std::move(*process));
        else std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(running.size() == BackgroundProcess::kLimit);
    CHECK_FALSE(BackgroundProcess::start({.argv = {"sleep", "30"}}, nullptr, nullptr, nullptr));
    const auto before = std::chrono::steady_clock::now();
    running.clear();
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::seconds(1));
    bool recovered = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        auto process = BackgroundProcess::start({.argv = {"true"}}, nullptr, nullptr, nullptr);
        if (process) { recovered = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(recovered);
    CHECK_FALSE(BackgroundProcess::start({.argv = {"b3ed-no-such-program"}}, nullptr, nullptr, nullptr));
}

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

#ifndef _WIN32
TEST_CASE("process: long-lived process with callbacks") {
    std::mutex m;
    std::condition_variable cv;
    std::string out;
    std::string err;
    std::optional<int> exit_code;
    auto p = Process::start(
        {.argv = {"sh", "-c", "while read line; do echo \"got $line\"; echo e >&2; done; exit 5"}},
        [&](std::string_view d) {
            const std::scoped_lock lock(m);
            out += d;
            cv.notify_all();
        },
        [&](std::string_view d) {
            const std::scoped_lock lock(m);
            err += d;
        },
        [&](int code) {
            const std::scoped_lock lock(m);
            exit_code = code;
            cv.notify_all();
        });
    REQUIRE(p);
    REQUIRE((*p)->write("one\ntwo\n"));
    {
        std::unique_lock lock(m);
        cv.wait_for(lock, std::chrono::seconds(5), [&] { return out.find("got two\n") != std::string::npos; });
        CHECK(out == "got one\ngot two\n");
    }
    (*p)->close_stdin();
    {
        std::unique_lock lock(m);
        cv.wait_for(lock, std::chrono::seconds(5), [&] { return exit_code.has_value(); });
        CHECK(exit_code == 5);
        CHECK(err == "e\ne\n");
    }
    CHECK_FALSE((*p)->running());

    // Процесс, который не завершается сам, убивается деструктором (без зависания).
    auto sleeper = Process::start({.argv = {"sleep", "30"}}, nullptr, nullptr, nullptr);
    REQUIRE(sleeper);
    CHECK((*sleeper)->running());
    const auto t0 = std::chrono::steady_clock::now();
    sleeper->reset();
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3));
    CHECK_FALSE(Process::start({.argv = {"b3ed-no-such-program"}}, nullptr, nullptr, nullptr));
}
#endif
