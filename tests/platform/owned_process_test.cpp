// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include <atomic>
#include <condition_variable>
#include <fstream>
#include <thread>
#include "platform/owned_process.hpp"
#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::platform;
using namespace std::chrono_literals;

namespace {
bool running(int pid) {
    std::ifstream status("/proc/" + std::to_string(pid) + "/stat");
    std::string line; std::getline(status, line);
    const auto end = line.rfind(')');
    return end != std::string::npos && end + 2 < line.size() && line[end + 2] != 'Z';
}
bool wait_until(const std::function<bool()>& ready) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (ready()) return true;
        std::this_thread::sleep_for(5ms);
    }
    return false;
}
}

TEST_CASE("owned process: argv, cwd, env, stdin and nonzero exit are preserved") {
    test::TempDir dir;
    const std::string input("é\0hello", 8);
    const std::string literal = "a b;$HOME'\"\\";
    auto result = run_owned_process({.argv = {"python3", "-c",
        "import os,sys;sys.stdout.buffer.write(sys.stdin.buffer.read());print(os.getcwd()+'|'+os.environ['B3ED_VALUE']+'|'+sys.argv[1]);sys.stderr.write('err');sys.exit(7)", literal},
        .cwd = dir.path(), .env = {{"B3ED_VALUE", "é value"}}}, input, std::chrono::steady_clock::now() + 5s, 65536);
    REQUIRE(result); CHECK(result->exit_code == 7); CHECK(result->err == "err");
    CHECK(result->out == input + fs::to_utf8(std::filesystem::canonical(dir.path())) + "|é value|" + literal + '\n');
    const auto program = dir.path() / "local-program";
    { std::ofstream(program) << "#!/bin/sh\nprintf child-path"; }
    std::filesystem::permissions(program, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write | std::filesystem::perms::owner_exec);
    const auto lookup = run_owned_process({.argv = {"local-program"}, .cwd = dir.path(), .env = {{"PATH", fs::to_utf8(dir.path())}}},
        {}, std::chrono::steady_clock::now() + 5s, 100);
    REQUIRE(lookup); CHECK(lookup->out == "child-path");
}

TEST_CASE("owned process: simultaneous stdin, stdout and stderr exceed pipe capacity without deadlock") {
    const std::string input(1048576, 'x');
    const auto result = run_owned_process({.argv = {"python3", "-c",
        "import sys,threading\nt=threading.Thread(target=lambda:sys.stderr.buffer.write(b'e'*524288));t.start()\n"
        "while data:=sys.stdin.buffer.read(65536):sys.stdout.buffer.write(data);sys.stdout.buffer.flush()\n"
        "t.join();sys.stderr.buffer.flush()"}}, input, std::chrono::steady_clock::now() + 10s, input.size() + 524288);
    REQUIRE(result); CHECK(result->exit_code == 0); CHECK(result->out == input); CHECK(result->err == std::string(524288, 'e'));
}

TEST_CASE("owned process: exact combined output limits and ignored stdin are bounded") {
    const auto exact = run_owned_process({.argv = {"sh", "-c", "printf abc; printf de >&2"}}, {}, std::chrono::steady_clock::now() + 5s, 5);
    REQUIRE(exact); CHECK(exact->out == "abc"); CHECK(exact->err == "de");
    const auto too_big = run_owned_process({.argv = {"sh", "-c", "printf abc; printf de >&2; sleep 30"}}, {}, std::chrono::steady_clock::now() + 5s, 4);
    REQUIRE_FALSE(too_big); CHECK(too_big.error().code == kErrorProcessOutputLimit);
    const auto ignored = run_owned_process({.argv = {"true"}}, std::string(1048576, 'x'), std::chrono::steady_clock::now() + 5s, 0);
    REQUIRE(ignored); CHECK(ignored->exit_code == 0);
    const auto missing = run_owned_process({.argv = {"b3ed-no-such-program"}}, {}, std::chrono::steady_clock::now() + 5s, 0);
    REQUIRE_FALSE(missing); CHECK(missing.error().code == kErrorNotFound);
    CHECK_FALSE(run_owned_process({.argv = {"true"}}, {}, std::chrono::steady_clock::now() - 1s, 0));
    const auto cancelled = run_owned_process({.argv = {"true"}}, {}, std::chrono::steady_clock::now() + 5s, 0, [] { return true; });
    REQUIRE_FALSE(cancelled); CHECK(cancelled.error().code == kErrorCancelled);
}

TEST_CASE("owned process: closed output streams do not bypass timeout or cancellation") {
    const auto before = std::chrono::steady_clock::now();
    const auto result = run_owned_process({.argv = {"sh", "-c", "exec 1>&- 2>&-; sleep 30"}}, {}, before + 200ms, 0);
    REQUIRE_FALSE(result); CHECK(result.error().code == kErrorProcessTimeout);
    CHECK(std::chrono::steady_clock::now() - before < 2s);
    std::atomic<bool> stop{false};
    const std::jthread canceller([&] { std::this_thread::sleep_for(100ms); stop = true; });
    const auto cancelled = run_owned_process({.argv = {"sh", "-c", "exec 1>&- 2>&-; sleep 30"}}, {}, std::chrono::steady_clock::now() + 5s, 0, [&] { return stop.load(); });
    REQUIRE_FALSE(cancelled); CHECK(cancelled.error().code == kErrorCancelled);
}

TEST_CASE("owned process: timeout kills a descendant that has already closed its stdio") {
    test::TempDir dir;
    const auto marker = dir.path() / "child";
    const auto result = run_owned_process({.argv = {"python3", "-c",
        "import subprocess,sys,time;p=subprocess.Popen([sys.executable,'-c','import time;time.sleep(30)'],stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL);open(sys.argv[1],'w').write(str(p.pid));time.sleep(30)", fs::to_utf8(marker)}},
        {}, std::chrono::steady_clock::now() + 1s, 0);
    REQUIRE_FALSE(result); CHECK(result.error().code == kErrorProcessTimeout);
    int child = 0; std::ifstream(marker) >> child; REQUIRE(child > 0);
    CHECK(wait_until([&] { return !running(child); }));
}

TEST_CASE("owned process: normal leader exit also removes background descendants and inherited pipes") {
    for (const bool close_stdio : {false, true}) {
        CAPTURE(close_stdio);
        test::TempDir dir;
        const auto marker = dir.path() / "child";
        const auto before = std::chrono::steady_clock::now();
        const auto result = run_owned_process({.argv = {"sh", "-c",
            close_stdio ? "sleep 30 </dev/null >/dev/null 2>&1 & printf %s $! > \"$1\"" : "sleep 30 & printf %s $! > \"$1\"", "sh", fs::to_utf8(marker)}}, {}, before + 5s, 0);
        REQUIRE(result); CHECK(result->exit_code == 0); CHECK(std::chrono::steady_clock::now() - before < 2s);
        int child = 0; std::ifstream(marker) >> child; REQUIRE(child > 0);
        CHECK(wait_until([&] { return !running(child); }));
    }
}

TEST_CASE("owned process: cancellation sends kill even while its supervising worker cannot advance") {
    test::TempDir dir;
    const auto marker = dir.path() / "child";
    auto control = std::make_shared<ProcessControl>();
    std::mutex mutex;
    std::condition_variable_any condition;
    bool released = false;
    std::atomic<int> checks{0};
    std::optional<Result<ProcessOutput>> result;
    std::jthread worker([&](const std::stop_token& stop) {
        result = run_owned_process({.argv = {"python3", "-c",
            "import os,subprocess,sys,time;p=subprocess.Popen([sys.executable,'-c','import time;time.sleep(30)']);open(sys.argv[1],'w').write(str(p.pid));time.sleep(30)", fs::to_utf8(marker)}},
            {}, std::chrono::steady_clock::now() + 10s, 0, [&] {
                if (++checks == 3) {
                    std::unique_lock lock(mutex); condition.wait(lock, stop, [&] { return released; });
                }
                return stop.stop_requested();
            }, control);
    });
    // Создание файла предшествует записи PID. Также нужен реально заблокированный работник.
    int child = 0;
    REQUIRE(wait_until([&] {
        if (checks.load() != 3) return false;
        std::ifstream stream(marker);
        return static_cast<bool>(stream >> child) && child > 0;
    }));
    control->cancel();
    // Работник всё ещё заблокирован в проверке; завершение не зависит от его poll.
    CHECK(checks.load() == 3); CHECK(wait_until([&] { return !running(child); }));
    { const std::scoped_lock lock(mutex); released = true; condition.notify_all(); }
    worker.join(); REQUIRE(result); REQUIRE_FALSE(*result); CHECK(result->error().code == kErrorCancelled);
}

TEST_CASE("owned process: internal launcher cannot execute a program without the launch barrier") {
    test::TempDir dir;
    const auto marker = dir.path() / "must-not-exist";
    const auto executable = fs::executable_path(); REQUIRE(executable);
    const auto result = run_process({.argv = {fs::to_utf8(*executable), "--process-launcher", "touch", fs::to_utf8(marker)}});
    REQUIRE(result); CHECK(result->exit_code == 125); CHECK_FALSE(std::filesystem::exists(marker));
}
