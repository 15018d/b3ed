// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Проверка настоящих API Windows; helpers живут в том же executable, без Unix shell.
#include <doctest/doctest.h>
#include "platform/windows.hpp"
#include "platform/content_digest.hpp"
#include "platform/file_watcher.hpp"
#include "platform/fs.hpp"
#include "platform/owned_process.hpp"
#include "terminal/session.hpp"
#include "lsp/protocol.hpp"
#include "workspace/file_filter.hpp"
#include "plugins/file_io.hpp"
#include "workspace/workspace.hpp"
#include "tests/temp_dir.hpp"
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <thread>

using namespace b3ed;
using namespace b3ed::platform;
using namespace std::chrono_literals;
namespace {
ProcessOptions child_options(std::string mode) {
    const auto executable = fs::executable_path();
    REQUIRE(executable);
    return {.argv = {fs::to_utf8(*executable), "--windows-child", std::move(mode)}};
}
void emit(std::string_view bytes, FILE* stream = stdout) { std::fwrite(bytes.data(), 1, bytes.size(), stream); std::fflush(stream); }
bool wine() { return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr; }
}
// Вызывается до doctest; аргументы уже переведены из UTF-16 в UTF-8.
int run_windows_test_child(int argc, char** argv) {
    const std::string_view mode(argv[2]);
    if (mode == "sleep") { Sleep(30000); return 0; }
    if (mode == "closed-output") { std::fclose(stdin); std::fclose(stdout); std::fclose(stderr); Sleep(30000); return 0; }
    if (mode == "flood") { for (int i = 0; i < 1000; ++i) emit(std::string(4096, 'x')); return 0; }
    if (mode == "arguments") {
        for (int i = 3; i < argc; ++i) { emit(argv[i]); emit(std::string_view("\0", 1)); }
        auto value = win::environment_path(L"B3ED_TEST_VALUE");
        if (value) emit(win::utf8(value->native()));
        emit("|" + fs::to_utf8(std::filesystem::current_path()));
        return 7;
    }
    if (mode == "echo") {
        std::jthread errors([] { emit(std::string(524288, 'e'), stderr); });
        std::array<char, 65536> bytes{};
        while (const auto count = std::fread(bytes.data(), 1, bytes.size(), stdin)) emit({bytes.data(), count});
        return 0;
    }
    if (mode == "lock") {
        const auto lock = fs::FileLock::try_lock(fs::from_utf8(argv[3]));
        return !lock && lock.error().code == fs::FileLock::kLockBusy ? 0 : 1;
    }
    if (mode == "tree") {
        auto executable = fs::executable_path();
        if (!executable) return 2;
        auto command = win::quote_argument(executable->native()) + L" --windows-child sleep";
        STARTUPINFOW startup{}; startup.cb = sizeof(startup);
        PROCESS_INFORMATION info{};
        if (!CreateProcessW(executable->c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info)) return 3;
        const win::Handle process(info.hProcess), thread(info.hThread);
        emit(std::to_string(info.dwProcessId));
        Sleep(30000); return 0;
    }
    return 125;
}
int run_windows_fake_reader(const char* path, const char* limit) {
    const auto file = fs::from_utf8(path);
    const auto mode = fs::to_utf8(file.filename());
    if (mode == "slow") { std::ofstream(fs::from_utf8(std::string(path) + ".started")); Sleep(30000); return 0; }
    if (mode == "late") { Sleep(200); emit(R"({"ok":true,"text":"late"})"); return 0; }
    if (mode == "bad") { emit("invalid"); return 0; }
    if (mode == "exit") return 17;
    if (mode == "overflow") { emit(std::string(9000000, '\0')); return 0; }
    return plugins::run_file_reader(path, limit);
}
TEST_CASE("Windows files: Unicode, binary snapshots, digests, quotas and cancellation") {
    test::TempDir dir;
    const auto path = dir.path() / fs::from_utf8("текст 🙂.txt");
    const std::string bytes("a\0\r\n\x1a", 5);
    REQUIRE(fs::write_file_atomic(path, bytes));
    auto snapshot = fs::read_file_snapshot(path);
    REQUIRE(snapshot); CHECK(snapshot->bytes == bytes);
    CHECK(snapshot->digest == *fs::content_digest(bytes));
    CHECK(snapshot->revision == **fs::file_revision(path));
    auto too_large = fs::read_file_bounded(path, bytes.size() - 1);
    REQUIRE_FALSE(too_large); CHECK(too_large.error().code == fs::kErrorTooLarge);
    auto cancelled = fs::read_file_bounded(path, 100, [] { return true; });
    REQUIRE_FALSE(cancelled); CHECK(cancelled.error().code == ECANCELED);
    CHECK_FALSE(fs::read_file(dir.path()));
    CHECK(*fs::verified_file_revision(path, snapshot->digest, {}) == std::optional<std::string>{snapshot->revision});
    REQUIRE(fs::write_file_atomic(path, "changed"));
    CHECK_FALSE(*fs::verified_file_revision(path, snapshot->digest, {}));
    CHECK(*fs::content_digest("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}
TEST_CASE("Windows files: checked publication, no replacement, read-only and interprocess locks") {
    test::TempDir dir; const auto path = dir.path() / "file";
    auto created = fs::write_file_checked(path, "old", {}, {});
    REQUIRE(created.published); CHECK_FALSE(created.error);
    CHECK(fs::write_file_checked(path, "new", {}, {}).error->code == fs::kErrorExists);
    CHECK(fs::write_file_checked(path, "new", "stale", {}).error->code == fs::kErrorConflict);
    auto replaced = fs::write_file_checked(path, "new", "old", {});
    REQUIRE(replaced.published); CHECK_FALSE(replaced.error);
    CHECK(*fs::read_file(path) == "new");
    auto cancelled = fs::write_file_checked(path, "cancel", "new", [] { return true; });
    CHECK_FALSE(cancelled.published); CHECK(*fs::read_file(path) == "new");
    REQUIRE(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY));
    CHECK_FALSE(fs::write_file_atomic(path, "lost"));
    REQUIRE(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL));
    CHECK_FALSE(fs::create_new_file(path));
    const auto other = dir.path() / "other"; REQUIRE(fs::create_new_file(other));
    CHECK(fs::rename_no_replace(other, path).error().code == fs::kErrorExists);
    const auto lock_path = dir.path() / "session.lock";
    auto lock = fs::FileLock::try_lock(lock_path); REQUIRE(lock);
    auto options = child_options("lock"); options.argv.push_back(fs::to_utf8(lock_path));
    const auto result = run_process(options); REQUIRE(result); CHECK(result->exit_code == 0);
}
TEST_CASE("Windows processes: Unicode argv, empty arguments, quoting, cwd and environment") {
    test::TempDir dir;
    const auto cwd = dir.path() / fs::from_utf8("каталог 🙂"); std::filesystem::create_directory(cwd);
    auto options = child_options("arguments");
    const std::vector<std::string> values = {"", "two words", "trailing\\", "a\\\"b", "quote\"", "Привет 🙂", "$HOME;&|<>"};
    options.argv.insert(options.argv.end(), values.begin(), values.end());
    options.cwd = cwd; options.env = {{"b3ed_test_value", "Unicode 🙂"}};
    const auto output = run_process(options); REQUIRE(output);
    CHECK(output->exit_code == 7);
    std::string expected;
    for (const auto& value : values) { expected += value; expected += '\0'; }
    expected += "Unicode 🙂|" + fs::to_utf8(cwd);
    CHECK(output->out == expected);
}
TEST_CASE("Windows processes: simultaneous binary input and both output pipes") {
    const std::string input = std::string(1048576, 'x') + std::string("\0\r\n\x1a", 4);
    const auto output = run_process(child_options("echo"), input, {}, input.size() + 524288);
    REQUIRE(output); CHECK(output->exit_code == 0); CHECK(output->out == input); CHECK(output->err == std::string(524288, 'e'));
}
TEST_CASE("Windows processes: deadlines, cancellation, closed output and output limits") {
    const auto timed = run_owned_process(child_options("closed-output"), {}, std::chrono::steady_clock::now() + 100ms, 100);
    REQUIRE_FALSE(timed); CHECK(timed.error().code == kErrorProcessTimeout);
    const auto flood = run_owned_process(child_options("flood"), {}, std::chrono::steady_clock::now() + 5s, 100);
    REQUIRE_FALSE(flood); CHECK(flood.error().code == kErrorProcessOutputLimit);
    std::stop_source source;
    std::jthread cancel([&] { std::this_thread::sleep_for(100ms); source.request_stop(); });
    const auto stopped = run_process(child_options("sleep"), std::string(1048576, 'x'), source.get_token());
    REQUIRE_FALSE(stopped); CHECK(stopped.error().code == kErrorCancelled);
    const auto missing = run_process({.argv = {"b3ed-no-such-program"}});
    REQUIRE_FALSE(missing); CHECK(missing.error().code == kErrorNotFound);
}
TEST_CASE("Windows processes: cancelling a parent terminates descendants") {
    std::mutex mutex; std::condition_variable changed; std::string output; bool done = false;
    auto process = Process::start(child_options("tree"), [&](auto bytes) { const std::scoped_lock lock(mutex); output += bytes; changed.notify_one(); }, {},
        [&](int) { const std::scoped_lock lock(mutex); done = true; changed.notify_one(); });
    REQUIRE(process);
    {
        std::unique_lock lock(mutex);
        REQUIRE(changed.wait_for(lock, 5s, [&] { return !output.empty(); }));
    }
    const auto pid = static_cast<DWORD>(std::stoul(output));
    const win::Handle descendant(OpenProcess(SYNCHRONIZE, FALSE, pid));
    REQUIRE(descendant);
    (*process)->kill();
    CHECK(WaitForSingleObject(descendant.get(), 5000) == WAIT_OBJECT_0);
    std::unique_lock lock(mutex); CHECK(changed.wait_for(lock, 5s, [&] { return done; }));
}
TEST_CASE("Windows LSP: drive paths and UNC paths roundtrip as file URIs") {
    const auto local = fs::from_utf8("C:/каталог/a b.cpp");
    const auto uri = lsp::uri_from_path(local);
    CHECK(uri.starts_with("file:///C:/")); CHECK(uri.find("a%20b.cpp") != std::string::npos);
    REQUIRE(lsp::path_from_uri(uri)); CHECK(lsp::path_from_uri(uri)->lexically_normal() == local.lexically_normal());
    const auto unc = fs::from_utf8("//server/share/a b.cpp");
    CHECK(lsp::uri_from_path(unc) == "file://server/share/a%20b.cpp");
    REQUIRE(lsp::path_from_uri("file://server/share/a%20b.cpp"));
    CHECK(lsp::path_from_uri("file://server/share/a%20b.cpp")->lexically_normal() == unc.lexically_normal());
}
TEST_CASE("Windows terminal: ConPTY produces a VT frame and exits") {
    if (wine()) { MESSAGE("ConPTY requires native Windows; skipped under Wine"); return; }
    terminal::Session session({.argv = {"cmd.exe", "/d", "/c", "echo B3ED_CONPTY & set /p B3ED_DONE="}}, 24, 80, 100, [] {});
    const auto contains_marker = [&] {
        const auto snapshot = session.snapshot();
        if (!snapshot->frame) return false;
        for (const auto& row : snapshot->frame->lines) {
            std::string text;
            for (const auto& cell : *row) text += terminal::cell_text(cell);
            if (text.find("B3ED_CONPTY") != std::string::npos) return true;
        }
        return false;
    };
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!contains_marker() && !session.finished() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(10ms);
    REQUIRE(contains_marker());
    session.resize(30, 90);
    REQUIRE(session.text("done"));
    REQUIRE(session.key({.key = terminal::Key::Enter}));
    while (!session.finished() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(10ms);
    REQUIRE(session.finished()); CHECK(session.snapshot()->error.empty());
    CHECK(session.snapshot()->exit_code == 0);
}

TEST_CASE("Windows paths: picker accepts native separators and Unicode") {
    const auto query = split_path_query("C:\\каталог\\prefix", fs::from_utf8("D:/work"));
    CHECK(query.dir == fs::from_utf8("C:/каталог")); CHECK(query.name == "prefix");
}

TEST_CASE("Windows paths: unsupported UNC paths fail before losing the server name") {
    const auto path = fs::from_utf8("//b3ed-unreachable-server/share/file.txt");
    CHECK(fs::to_generic_utf8(path) == "//b3ed-unreachable-server/share/file.txt");
    CHECK_FALSE(fs::check_path_support(path));
    CHECK_FALSE(fs::read_file(path));
    CHECK_FALSE(fs::AtomicFile::create(path));
    CHECK_FALSE(fs::write_file_checked(path, "text", {}, {}).published);
    Workspace workspace;
    CHECK_FALSE(workspace.open(path));
    CHECK(workspace.buffers().empty());
    const auto query = split_path_query("\\\\b3ed-unreachable-server\\share\\file", fs::from_utf8("C:/work"));
    CHECK(fs::to_generic_utf8(query.dir) == "//b3ed-unreachable-server/share/");
    CHECK_FALSE(list_directory(query.dir, {}));
}

TEST_CASE("Windows processes: PATH overrides find a local executable before launch") {
    test::TempDir dir;
    const auto executable = fs::executable_path(); REQUIRE(executable);
    std::filesystem::copy_file(*executable, dir.path() / "b3ed-local.exe");
    ProcessOptions options{.argv = {"b3ed-local", "--windows-child", "arguments", "found"}, .cwd = dir.path(),
        .env = {{"PATH", fs::to_utf8(dir.path())}}};
    const auto result = run_process(options); REQUIRE(result); CHECK(result->exit_code == 7);
    CHECK(result->out.starts_with(std::string("found\0", 6)));
}
