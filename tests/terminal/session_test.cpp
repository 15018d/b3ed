// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "terminal/session.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <fstream>
#include <thread>

#include "tests/temp_dir.hpp"
#include "tests/process_state.hpp"
#include "platform/fs.hpp"
using namespace b3ed;
using namespace b3ed::terminal;
namespace {
std::shared_ptr<const Snapshot> wait(Session& session,
                                     const std::function<bool(const Snapshot&)>& predicate) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (std::chrono::steady_clock::now() < limit) {
        auto snapshot = session.snapshot();
        if (predicate(*snapshot)) return snapshot;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    FAIL("terminal session timed out");
    return session.snapshot();
}
[[maybe_unused]] std::string text(const Snapshot& snapshot) {
    if (!snapshot.frame || snapshot.frame->lines.empty()) return {};
    const auto& frame = *snapshot.frame;
    return selected_text(frame, {frame.first_line, 0},
                         {frame.first_line + frame.lines.size() - 1, frame.columns});
}
}  // namespace
TEST_CASE("terminal session: an invalid shell reports failure without blocking the caller") {
    Session session({.argv = {"b3ed-no-such-terminal-program"}}, 24, 80, 100, [] {});
    const auto result =
        wait(session, [](const Snapshot& snapshot) { return snapshot.state == State::Failed; });
    CHECK_FALSE(result->error.empty());
    CHECK_FALSE(session.text("input after failed launch"));
}
TEST_CASE("terminal session: real PTY has size, directory and terminal environment") {
    test::TempDir dir;
    Session session(
        {.argv = {"/bin/sh", "-c",
                  "test -t 0 && test -t 1 && stty size; pwd; printf '%s' \"$TERM\"; exit 7"},
         .cwd = dir.path(),
         .env = {{"TERM", "xterm-256color"}}},
        12, 63, 100, [] {});
    const auto result =
        wait(session, [](const Snapshot& snapshot) { return snapshot.state == State::Exited; });
    CHECK(result->exit_code == 7);
    const auto output = text(*result);
    CHECK(output.find("12 63") != std::string::npos);
    CHECK(output.find(dir.path().string()) != std::string::npos);
    CHECK(output.find("xterm-256color") != std::string::npos);
}
TEST_CASE("terminal session: real input, resize and output continue in the background") {
    Session session({.argv = {"/bin/sh", "-c",
                              "stty -echo; printf 'READY\\r\\n'; read line; stty size; printf "
                              "'DONE:%s\\r\\n' \"$line\""}},
                    10, 80, 100, [] {});
    wait(session, [](const Snapshot& snapshot) {
        return text(snapshot).find("READY") != std::string::npos;
    });
    session.resize(15, 70);
    REQUIRE(session.text("hello"));
    REQUIRE(session.key({Key::Enter, 0, 0}));
    const auto result =
        wait(session, [](const Snapshot& snapshot) { return snapshot.state == State::Exited; });
    CHECK(text(*result).find("15 70") != std::string::npos);
    CHECK(text(*result).find("DONE:hello") != std::string::npos);
}
TEST_CASE("terminal session: Ctrl-C reaches the foreground job") {
    Session session({.argv = {"/bin/sh", "-c",
                              "trap 'printf INTERRUPTED; exit 9' INT; stty -echo; printf READY; "
                              "while :; do sleep 1; done"}},
                    10, 80, 100, [] {});
    wait(session, [](const Snapshot& snapshot) {
        return text(snapshot).find("READY") != std::string::npos;
    });
    REQUIRE(session.key({Key::Char, U'c', 4}));
    const auto result =
        wait(session, [](const Snapshot& snapshot) { return snapshot.state == State::Exited; });
    CHECK(text(*result).find("INTERRUPTED") != std::string::npos);
    CHECK(result->exit_code == 9);
}
TEST_CASE("terminal session: close interrupts a blocked writer and kills background jobs") {
    Session session(
        {.argv = {"/bin/sh", "-c", "stty -echo -icanon; sleep 100 & printf READY; sleep 100"}}, 10,
        80, 100, [] {});
    wait(session, [](const Snapshot& snapshot) {
        return text(snapshot).find("READY") != std::string::npos;
    });
    REQUIRE(session.text(std::string(2000000, 'x')));
    session.close();
    const auto result =
        wait(session, [](const Snapshot& snapshot) { return snapshot.state == State::Exited; });
    CHECK(result->state == State::Exited);
    CHECK_FALSE(session.text("more"));
}
TEST_CASE("terminal session: oversized paste is rejected as a whole") {
    Session session({.argv = {"/bin/sh", "-c", "printf READY; sleep 100"}}, 10, 80, 100, [] {});
    wait(session, [](const Snapshot& snapshot) {
        return text(snapshot).find("READY") != std::string::npos;
    });
    CHECK_FALSE(session.paste(std::string(5 * 1024 * 1024, 'x')));
    session.close();
    wait(session, [](const Snapshot& snapshot) { return snapshot.state == State::Exited; });
}
TEST_CASE("terminal session: close removes background processes with closed standard streams") {
    const test::TempDir dir;
    const auto marker = dir.path() / "child";
    Session session({.argv = {"python3", "-c",
        "import subprocess,sys,time;p=subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)'],"
        "stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL);"
        "open(sys.argv[1],'w').write(str(p.pid));print('READY',flush=True);time.sleep(60)", marker.string(),},},
        10, 80, 100, [] {});
    wait(session, [](const Snapshot& snapshot) { return text(snapshot).find("READY") != std::string::npos; });
    int child = 0;
    std::ifstream(marker) >> child;
    REQUIRE(child > 0);
    REQUIRE(test::process_running(child));
    session.close();
    wait(session, [](const Snapshot& snapshot) { return snapshot.state == State::Exited; });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (test::process_running(child) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK_FALSE(test::process_running(child));
}
TEST_CASE("terminal session: running terminal does not retain an editor file lock") {
    const test::TempDir dir;
    const auto path = dir.path() / "editor.lock";
    auto acquired = fs::FileLock::try_lock(path);
    REQUIRE(acquired);
    std::optional<fs::FileLock> lock{std::move(*acquired)};
    Session session({.argv = {"/bin/sh", "-c", "printf READY; sleep 60"}}, 10, 80, 100, [] {});
    wait(session, [](const Snapshot& snapshot) { return text(snapshot).find("READY") != std::string::npos; });
    lock.reset();
    CHECK(fs::FileLock::try_lock(path));
    session.close();
    wait(session, [](const Snapshot& snapshot) { return snapshot.state == State::Exited; });
}
#ifdef __FreeBSD__
TEST_CASE("terminal session: shell exit removes a descendant that created a new session") {
    const test::TempDir dir;
    const auto marker = dir.path() / "detached";
    Session session({.argv = {"python3", "-c",
        "import subprocess,sys;p=subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)'],"
        "start_new_session=True,stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL);"
        "open(sys.argv[1],'w').write(str(p.pid))", marker.string(),},}, 10, 80, 100, [] {});
    wait(session, [](const Snapshot& snapshot) { return snapshot.state == State::Exited; });
    int child = 0;
    std::ifstream(marker) >> child;
    REQUIRE(child > 0);
    CHECK_FALSE(test::process_running(child));
}
#endif
TEST_CASE("terminal session: launch errors preserve the caller and early close is safe") {
    Session failed({.argv = {"/bin/sh"}, .cwd = "/b3ed-no-such-directory"}, 10, 80, 100, [] {});
    wait(failed, [](const Snapshot& snapshot) { return snapshot.state == State::Failed; });
    Session closing({.argv = {"/bin/sh"}}, 10, 80, 100, [] {});
    closing.close();
    wait(closing, [](const Snapshot& snapshot) { return snapshot.state == State::Exited; });
}
