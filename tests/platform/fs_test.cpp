// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "platform/fs.hpp"

#include <doctest/doctest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <filesystem>
#include <cerrno>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <thread>

#include "platform/content_digest.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;

TEST_CASE("fs: content digests use SHA-256 and preserve binary chunk boundaries") {
    const auto empty = fs::content_digest("");
    REQUIRE(empty);
    CHECK(*empty == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const auto abc = fs::content_digest("abc");
    REQUIRE(abc);
    CHECK(*abc == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    auto chunked = fs::ContentDigest::create();
    REQUIRE(chunked);
    REQUIRE(chunked->update("a"));
    REQUIRE(chunked->update(""));
    REQUIRE(chunked->update("bc"));
    const auto chunks = chunked->finish();
    REQUIRE(chunks);
    CHECK(*chunks == *abc);
    const auto binary = fs::content_digest(std::string("a\0b", 3));
    const auto plain = fs::content_digest("a");
    REQUIRE(binary);
    REQUIRE(plain);
    CHECK(*binary != *plain);
}

TEST_CASE("fs: content verification rejects changed bytes, unstable reads and nonregular files") {
    const test::TempDir dir;
    const auto path = dir.path() / "raw";
    const std::string bytes("UTF8\0binary\r\n", 13);
    REQUIRE(fs::write_file_atomic(path, bytes));
    const auto hash = fs::content_digest(bytes);
    REQUIRE(hash);
    const auto verified = fs::verified_file_revision(path, *hash, {});
    REQUIRE(verified);
    CHECK(*verified == *fs::file_revision(path));
    const auto mtime = std::filesystem::last_write_time(path);
    std::ofstream(path, std::ios::binary) << "changed bytes";
    std::filesystem::last_write_time(path, mtime);
    const auto changed = fs::verified_file_revision(path, *hash, {});
    REQUIRE(changed);
    CHECK_FALSE(*changed);
    CHECK_FALSE(fs::verified_file_revision(dir.path(), *hash, {}));
    CHECK_FALSE(fs::verified_file_revision(path, *hash, [] { return true; }));
    REQUIRE(fs::write_file_atomic(path, bytes));
    bool replaced = false;
    const auto unstable = fs::verified_file_revision(path, *hash, [&] {
        if (!std::exchange(replaced, true)) REQUIRE(fs::write_file_atomic(path, "replacement"));
        return false;
    });
    REQUIRE(unstable);
    CHECK_FALSE(*unstable);
}
namespace stdfs = std::filesystem;

namespace {

std::string slurp(const stdfs::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.is_open());
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

std::size_t count_entries(const stdfs::path& dir) {
    return static_cast<std::size_t>(std::distance(stdfs::directory_iterator(dir), {}));
}

}  // namespace

TEST_CASE("fs: checked creation publishes full bytes without overwriting any existing entry") {
    test::TempDir dir;
    const auto path = dir.path() / "create.txt";
    const std::string text("é\r\n\0end", 8);
    const auto result = fs::write_file_checked(path, text, std::nullopt, {});
    REQUIRE_FALSE(result.error); CHECK(result.published); CHECK(*fs::read_file(path) == text);
    const auto repeated = fs::write_file_checked(path, "other", std::nullopt, {});
    REQUIRE(repeated.error); CHECK(repeated.error->code == fs::kErrorExists); CHECK_FALSE(repeated.published);
    CHECK(*fs::read_file(path) == text);
    const auto empty = fs::write_file_checked(dir.path() / "empty", "", std::nullopt, {});
    CHECK_FALSE(empty.error); CHECK(empty.published);
    CHECK(count_entries(dir.path()) == 2);
}

TEST_CASE("fs: checked replacement requires exact existing contents and cleans temporary files") {
    test::TempDir dir;
    const auto path = dir.path() / "replace.txt";
    { std::ofstream(path) << "original"; }
    const auto conflict = fs::write_file_checked(path, "new", std::string("wrong"), {});
    REQUIRE(conflict.error); CHECK(conflict.error->code == fs::kErrorConflict); CHECK_FALSE(conflict.published);
    const auto changed = fs::write_file_checked(path, "new é🙂", std::string("original"), {});
    CHECK_FALSE(changed.error); CHECK(changed.published); CHECK(*fs::read_file(path) == "new é🙂");
    const auto emptied = fs::write_file_checked(path, "", std::string("new é🙂"), {});
    CHECK_FALSE(emptied.error); CHECK(emptied.published); CHECK(fs::read_file(path)->empty());
    const auto missing = fs::write_file_checked(dir.path() / "missing", "new", std::string(""), {});
    REQUIRE(missing.error); CHECK(missing.error->code == fs::kErrorConflict);
    CHECK(count_entries(dir.path()) == 1);
}

TEST_CASE("fs: cancellation at each write stage preserves the original and removes staging files") {
    for (const bool replace : {false, true}) {
        bool completed = false;
        // Число проверок зависит и от чтения, и от повторной сверки ctime на UFS.
        // До первого успешного запуска отменяем по очереди каждую достигнутую точку.
        for (int stop_at = 1; stop_at <= 64 && !completed; ++stop_at) {
            CAPTURE(replace); CAPTURE(stop_at);
            test::TempDir dir;
            const auto path = dir.path() / "cancel.txt";
            if (replace) { std::ofstream(path) << "original"; }
            int checks = 0;
            const auto result = fs::write_file_checked(path, std::string(65537, 'x'),
                replace ? std::optional<std::string>{"original"} : std::nullopt, [&] { return ++checks >= stop_at; });
            if (!result.error) {
                CHECK(result.published);
                CHECK(checks < stop_at);
                completed = true;
                continue;
            }
            REQUIRE(result.error); CHECK(result.error->code == fs::kErrorWriteCancelled); CHECK_FALSE(result.published);
            CHECK(count_entries(dir.path()) == (replace ? 1 : 0));
            if (replace) CHECK(*fs::read_file(path) == "original");
        }
        CHECK(completed);
    }
}

TEST_CASE("fs: publication independently enforces create-only and existing-only semantics") {
    test::TempDir dir;
    const auto path = dir.path() / "race";
    auto create = fs::AtomicFile::create(path); REQUIRE(create); REQUIRE(create->write("ours"));
    bool published = false;
    const auto occupied = create->commit_checked(true, [&]() -> Status { std::ofstream(path) << "theirs"; return {}; }, published);
    REQUIRE_FALSE(occupied); CHECK(occupied.error().code == fs::kErrorExists); CHECK_FALSE(published);
    CHECK(*fs::read_file(path) == "theirs");
    auto replace = fs::AtomicFile::create(path); REQUIRE(replace); REQUIRE(replace->write("ours"));
    const auto vanished = replace->commit_checked(false, [&]() -> Status { std::filesystem::remove(path); return {}; }, published);
    REQUIRE_FALSE(vanished); CHECK(vanished.error().code == fs::kErrorConflict); CHECK_FALSE(published);
    CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("fs: checked replacement detects external changes during staging with preserved mtime") {
    test::TempDir dir;
    const auto path = dir.path() / "changed";
    { std::ofstream(path) << "old"; }
    const auto stamp = std::filesystem::last_write_time(path);
    int checks = 0;
    const auto changed = fs::write_file_checked(path, "ours", std::string("old"), [&] {
        if (++checks == 3) {
            REQUIRE(fs::write_file_atomic(path, "external"));
            std::filesystem::last_write_time(path, stamp);
        }
        return false;
    });
    REQUIRE(changed.error); CHECK(changed.error->code == fs::kErrorConflict); CHECK_FALSE(changed.published);
    CHECK(*fs::read_file(path) == "external"); CHECK(count_entries(dir.path()) == 1);
}

#ifdef __FreeBSD__
TEST_CASE("fs: checked writes tolerate delayed ctime but reject changed permissions") {
    for (const bool permissions : {false, true}) {
        const test::TempDir dir;
        const auto path = dir.path() / "checked";
        std::ofstream(path) << "old";
        const auto stamp = stdfs::last_write_time(path);
        int checks = 0;
        const auto outcome = fs::write_file_checked(path, "new", std::string("old"), [&] {
            if (++checks == 3) {
                if (permissions)
                    stdfs::permissions(path, stdfs::perms::owner_exec, stdfs::perm_options::add);
                else
                    stdfs::last_write_time(path, stamp);
            }
            return false;
        });
        if (permissions) {
            REQUIRE(outcome.error);
            CHECK(outcome.error.value_or(Error{}).code == fs::kErrorConflict);
            CHECK_FALSE(outcome.published);
            CHECK(*fs::read_file(path) == "old");
        } else {
            const auto error = outcome.error.value_or(Error{});
            INFO(error.message);
            CHECK_FALSE(outcome.error);
            CHECK(outcome.published);
            CHECK(*fs::read_file(path) == "new");
        }
    }
}
#endif

TEST_CASE("fs: checked writes reject leaf symlinks and special files while preserving hard links") {
    test::TempDir dir;
    const auto path = dir.path() / "file";
    const auto link = dir.path() / "link";
    { std::ofstream(path) << "old"; }
    std::filesystem::create_symlink(path, link);
    const auto create = fs::write_file_checked(link, "new", std::nullopt, {});
    REQUIRE(create.error); CHECK(create.error->code == fs::kErrorExists);
    const auto replace = fs::write_file_checked(link, "new", std::string("old"), {});
    REQUIRE(replace.error); CHECK(replace.error->code == fs::kErrorConflict);
    std::filesystem::remove(path);
    CHECK(fs::write_file_checked(link, "new", std::nullopt, {}).error->code == fs::kErrorExists);
    CHECK_FALSE(std::filesystem::exists(path));
    REQUIRE(::mkfifo(path.c_str(), 0600) == 0);
    CHECK(fs::write_file_checked(path, "new", std::string("old"), {}).error->code == fs::kErrorConflict);
    std::filesystem::remove(path);
    { std::ofstream(path) << "old"; }
    std::filesystem::permissions(path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
    const auto hard = dir.path() / "hard";
    std::filesystem::create_hard_link(path, hard);
    CHECK_FALSE(fs::write_file_checked(path, "new", std::string("old"), {}).error);
    CHECK(*fs::read_file(hard) == "old"); CHECK(*fs::read_file(path) == "new");
    CHECK(std::filesystem::status(path).permissions() == (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
}

TEST_CASE("fs: bounded reads preserve bytes and enforce exact size limits") {
    test::TempDir dir;
    const auto path = dir.path() / "bounded.txt";
    const std::string text("é\r\n\0end", 8);
    { std::ofstream(path, std::ios::binary) << text; }
    const auto exact = fs::read_file_bounded(path, text.size()); REQUIRE(exact); CHECK(*exact == text);
    const auto small = fs::read_file_bounded(path, text.size() - 1);
    REQUIRE_FALSE(small); CHECK(small.error().code == fs::kErrorTooLarge);
    CHECK_FALSE(fs::read_file_bounded(path, 0));
    { std::ofstream(path, std::ios::binary | std::ios::trunc); }
    CHECK(fs::read_file_bounded(path, 0)->empty());
    const auto folder = fs::read_file_bounded(dir.path(), 1024);
    REQUIRE_FALSE(folder); CHECK(folder.error().code == fs::kErrorNotRegular);
    CHECK_FALSE(fs::read_file_bounded(dir.path() / "missing", 1024));
}
TEST_CASE("fs: bounded reads reject FIFOs and devices without waiting for a producer") {
    test::TempDir dir;
    const auto path = dir.path() / "pipe";
    REQUIRE(::mkfifo(path.c_str(), 0600) == 0);
    const auto before = std::chrono::steady_clock::now();
    const auto fifo = fs::read_file_bounded(path, 1024);
    REQUIRE_FALSE(fifo); CHECK(fifo.error().code == fs::kErrorNotRegular);
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::seconds(1));
    const auto device = fs::read_file_bounded("/dev/zero", 1024);
    REQUIRE_FALSE(device); CHECK(device.error().code == fs::kErrorNotRegular);
#ifdef __linux__
    const auto proc = fs::read_file_bounded("/proc/self/status", 1);
    REQUIRE_FALSE(proc); CHECK(proc.error().code == fs::kErrorTooLarge);
#endif
}

TEST_CASE("fs: read_file") {
    test::TempDir dir;
    const auto path = dir.path() / "a.txt";

    auto missing = fs::read_file(path);
    REQUIRE_FALSE(missing);
    CHECK(missing.error().message.find("a.txt") != std::string::npos);

    auto is_dir = fs::read_file(dir.path());
    CHECK_FALSE(is_dir);

    std::string big(3 * 1024 * 1024 + 7, '\0');
    std::mt19937 rng(1);
    for (char& c : big) c = static_cast<char>(rng());
    { std::ofstream(path, std::ios::binary) << big; }
    auto r = fs::read_file(path);
    REQUIRE(r);
    CHECK(*r == big);

    { std::ofstream(path, std::ios::binary | std::ios::trunc); }
    r = fs::read_file(path);
    REQUIRE(r);
    CHECK(r->empty());
}

TEST_CASE("fs: file snapshots bind binary bytes, revision and digest to one stable read") {
    const test::TempDir dir;
    const auto path = dir.path() / "snapshot";
    const auto link = dir.path() / "link";
    std::string bytes((3 * 65536) + 7, '\0');
    std::mt19937 rng(7);
    for (char& c : bytes) c = static_cast<char>(rng());
    REQUIRE(fs::write_file_atomic(path, bytes));
    std::filesystem::create_symlink(path, link);
    const auto snapshot = fs::read_file_snapshot(link);
    REQUIRE(snapshot);
    CHECK(snapshot->bytes == bytes);
    REQUIRE(fs::file_revision(path));
    CHECK(snapshot->revision == *fs::file_revision(path));
    REQUIRE(fs::content_digest(bytes));
    CHECK(snapshot->digest == *fs::content_digest(bytes));
    REQUIRE(fs::write_file_atomic(path, ""));
    const auto empty = fs::read_file_snapshot(path);
    REQUIRE(empty);
    CHECK(empty->bytes.empty());
    CHECK(empty->digest == *fs::content_digest(""));
}

TEST_CASE("fs: ordinary reads and snapshots reject FIFO and devices without a producer") {
    const test::TempDir dir;
    const auto pipe = dir.path() / "pipe";
    REQUIRE(::mkfifo(pipe.c_str(), 0600) == 0);
    for (const auto& path : {pipe, std::filesystem::path("/dev/zero"), dir.path()}) {
        const auto plain = fs::read_file(path);
        REQUIRE_FALSE(plain);
        CHECK(plain.error().code == fs::kErrorNotRegular);
        const auto snapshot = fs::read_file_snapshot(path);
        REQUIRE_FALSE(snapshot);
        CHECK(snapshot.error().code == fs::kErrorNotRegular);
    }
}

TEST_CASE("fs: snapshots reject changes during reading including restored mtime") {
    const test::TempDir dir;
    const auto path = dir.path() / "unstable";
    const std::string bytes((3 * 65536) + 7, 'a');
    REQUIRE(fs::write_file_atomic(path, bytes));
    const auto time = std::filesystem::last_write_time(path);
    int checkpoints = 0;
    const auto snapshot = fs::read_file_snapshot(path, [&] {
        if (++checkpoints != 3) return false;  // открытый fd уже прочитан частично
        SUBCASE("growth") {
            std::ofstream(path, std::ios::app) << std::string(65536, 'b');
        }
        SUBCASE("truncation") {
            std::filesystem::resize_file(path, 1);
        }
        SUBCASE("atomic replacement") {
            REQUIRE(fs::write_file_atomic(path, bytes));
        }
        SUBCASE("in-place write with restored mtime") {
            std::ofstream(path, std::ios::binary) << std::string(bytes.size(), 'b');
            std::filesystem::last_write_time(path, time);
        }
        return false;
    });
    REQUIRE_FALSE(snapshot);
    CHECK(snapshot.error().code == fs::kErrorConflict);
}

TEST_CASE("fs: reads cancel before opening and between chunks without reserving sparse size") {
    const test::TempDir dir;
    const auto path = dir.path() / "sparse";
    const auto missing = fs::read_file_snapshot(path, [] { return true; });
    REQUIRE_FALSE(missing);
    CHECK(missing.error().code == ECANCELED);
    REQUIRE(fs::write_file_atomic(path, ""));
    // 8 GiB не выделяются ни на диске, ни в памяти загрузчика.
    std::filesystem::resize_file(path, std::uintmax_t{8} * 1024 * 1024 * 1024);
    int checkpoints = 0;
    const auto snapshot = fs::read_file_snapshot(path, [&] { return ++checkpoints >= 3; });
    REQUIRE_FALSE(snapshot);
    CHECK(snapshot.error().code == ECANCELED);
    checkpoints = 0;
    const auto bounded = fs::read_file_bounded(path, std::string{}.max_size(),
                                               [&] { return ++checkpoints >= 3; });
    REQUIRE_FALSE(bounded);
    CHECK(bounded.error().code == ECANCELED);
    const auto cancelled = fs::read_file_bounded(path, 0, [] { return true; });
    REQUIRE_FALSE(cancelled);
    CHECK(cancelled.error().code == ECANCELED);
}

TEST_CASE("fs: checked writes cancel while reading expected bytes without publication") {
    const test::TempDir dir;
    const auto path = dir.path() / "unchanged";
    const std::string bytes((3 * 65536) + 7, 'a');
    REQUIRE(fs::write_file_atomic(path, bytes));
    int checkpoints = 0;
    const auto result = fs::write_file_checked(path, "replacement", bytes,
                                               [&] { return ++checkpoints >= 4; });
    REQUIRE(result.error);
    CHECK(result.error->code == fs::kErrorWriteCancelled);
    CHECK_FALSE(result.published);
    REQUIRE(fs::read_file(path));
    CHECK(*fs::read_file(path) == bytes);
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path()), {}) == 1);
}

TEST_CASE("fs: atomic write creates and replaces") {
    test::TempDir dir;
    const auto path = dir.path() / "new.txt";

    REQUIRE(fs::write_file_atomic(path, "first"));
    CHECK(slurp(path) == "first");
    REQUIRE(fs::write_file_atomic(path, "second, longer"));
    CHECK(slurp(path) == "second, longer");
    REQUIRE(fs::write_file_atomic(path, ""));
    CHECK(slurp(path).empty());
    CHECK(count_entries(dir.path()) == 1);  // временные файлы не остаются
}

TEST_CASE("fs: uncommitted AtomicFile leaves the original untouched") {
    test::TempDir dir;
    const auto path = dir.path() / "keep.txt";
    REQUIRE(fs::write_file_atomic(path, "original"));
    {
        auto f = fs::AtomicFile::create(path);
        REQUIRE(f);
        REQUIRE(f->write("half-written garbage"));
        CHECK(count_entries(dir.path()) == 2);
        // commit() не вызван — как при ошибке кодирования посреди сохранения
    }
    CHECK(slurp(path) == "original");
    CHECK(count_entries(dir.path()) == 1);
}

TEST_CASE("fs: writing into a missing directory fails cleanly") {
    test::TempDir dir;
    const auto st = fs::write_file_atomic(dir.path() / "no" / "such" / "dir.txt", "x");
    CHECK_FALSE(st);
    CHECK_FALSE(st.error().message.empty());
}

TEST_CASE("fs: ordinary saves preserve special targets and their symlinks") {
    const test::TempDir dir;
    const auto fifo = dir.path() / "pipe";
    const auto link = dir.path() / "link";
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);
    stdfs::create_symlink(fifo.filename(), link);
    for (const auto& path : {fifo, link}) {
        const auto saved = fs::write_file_atomic(path, "must not replace the pipe");
        CHECK_FALSE(saved);
        struct stat info {};
        REQUIRE(::lstat(fifo.c_str(), &info) == 0);
        CHECK(S_ISFIFO(info.st_mode));
        CHECK(stdfs::is_symlink(link));
        CHECK(count_entries(dir.path()) == 2);
    }
}

TEST_CASE("fs: ordinary save rechecks the target type before publication") {
    const test::TempDir dir;
    const auto path = dir.path() / "target";
    const auto referent = dir.path() / "referent";
    REQUIRE(fs::write_file_atomic(referent, "untouched"));
    {
        auto file = fs::AtomicFile::create(path);
        REQUIRE(file);
        REQUIRE(file->write("replacement"));
        SUBCASE("a FIFO appeared") {
            REQUIRE(::mkfifo(path.c_str(), 0600) == 0);
        }
        SUBCASE("a directory appeared") {
            REQUIRE(stdfs::create_directory(path));
        }
        SUBCASE("a symlink appeared") {
            stdfs::create_symlink(referent.filename(), path);
        }
        const auto before = stdfs::symlink_status(path).type();
        const auto saved = file->commit();
        CHECK_FALSE(saved);
        CHECK(stdfs::symlink_status(path).type() == before);
        CHECK(slurp(referent) == "untouched");
    }
    CHECK(count_entries(dir.path()) == 2);  // staging убран и после отказа commit
}

TEST_CASE("fs: ordinary save respects permissions changed during staging") {
    if (::geteuid() == 0) return;
    const test::TempDir dir;
    const auto path = dir.path() / "target";
    REQUIRE(fs::write_file_atomic(path, "original"));
    {
        auto file = fs::AtomicFile::create(path);
        REQUIRE(file);
        REQUIRE(file->write("replacement"));
        stdfs::permissions(path, stdfs::perms::owner_read);
        CHECK_FALSE(file->commit());
        CHECK(slurp(path) == "original");
        CHECK(stdfs::status(path).permissions() == stdfs::perms::owner_read);
    }
    CHECK(count_entries(dir.path()) == 1);
}

TEST_CASE("fs: permissions are preserved") {
    test::TempDir dir;
    const auto path = dir.path() / "script.sh";
    REQUIRE(fs::write_file_atomic(path, "#!/bin/sh\n"));
    stdfs::permissions(path, stdfs::perms::owner_all | stdfs::perms::group_read);
    REQUIRE(fs::write_file_atomic(path, "#!/bin/sh\necho hi\n"));
    CHECK(stdfs::status(path).permissions() == (stdfs::perms::owner_all | stdfs::perms::group_read));
}

TEST_CASE("fs: new files respect umask instead of mkstemp's 0600") {
    test::TempDir dir;
    const auto path = dir.path() / "fresh.txt";
    const mode_t old = ::umask(022);
    REQUIRE(fs::write_file_atomic(path, "x"));
    ::umask(old);
    struct stat st {};
    REQUIRE(::stat(path.c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0644);
}

TEST_CASE("fs: symlinks survive saving") {
    test::TempDir dir;
    const auto real = dir.path() / "real.txt";
    const auto link = dir.path() / "link.txt";
    REQUIRE(fs::write_file_atomic(real, "v1"));
    stdfs::create_symlink("real.txt", link);  // относительная ссылка

    REQUIRE(fs::write_file_atomic(link, "v2"));
    CHECK(stdfs::is_symlink(link));
    CHECK(slurp(real) == "v2");

    SUBCASE("dangling symlink creates its target") {
        const auto dangling = dir.path() / "dangling.txt";
        stdfs::create_symlink("future.txt", dangling);
        REQUIRE(fs::write_file_atomic(dangling, "born"));
        CHECK(stdfs::is_symlink(dangling));
        CHECK(slurp(dir.path() / "future.txt") == "born");
    }
    SUBCASE("symlink loop is an error") {
        stdfs::create_symlink("loop2", dir.path() / "loop1");
        stdfs::create_symlink("loop1", dir.path() / "loop2");
        CHECK_FALSE(fs::write_file_atomic(dir.path() / "loop1", "x"));
    }
}

TEST_CASE("fs: read-only files are not overwritten") {
    if (::geteuid() == 0) return;  // root игнорирует права доступа
    test::TempDir dir;
    const auto path = dir.path() / "ro.txt";
    REQUIRE(fs::write_file_atomic(path, "locked"));
    stdfs::permissions(path, stdfs::perms::owner_read);
    CHECK_FALSE(fs::write_file_atomic(path, "changed"));
    CHECK(slurp(path) == "locked");
    stdfs::permissions(path, stdfs::perms::owner_all);
}

TEST_CASE("fs: UTF-8 path round trip") {
    const std::string name = "проект/файл ✓.txt";
    const std::filesystem::path p = fs::from_utf8(name);
    CHECK(fs::to_utf8(p) == name);
    CHECK(fs::to_utf8(p.filename()) == "файл ✓.txt");
}

TEST_CASE("fs: file lock is exclusive and released with the object") {
    test::TempDir dir;
    const auto path = dir.path() / "session.lock";
    {
        auto first = fs::FileLock::try_lock(path);
        REQUIRE(first);
        auto second = fs::FileLock::try_lock(path);  // другое открытие — как другой процесс
        REQUIRE_FALSE(second);
        CHECK(second.error().code == fs::FileLock::kLockBusy);
        fs::FileLock moved = std::move(*first);  // перенос не снимает блокировку
        CHECK_FALSE(fs::FileLock::try_lock(path));
    }
    CHECK(fs::FileLock::try_lock(path));
    CHECK(stdfs::exists(path));
    CHECK_FALSE(fs::FileLock::try_lock(dir.path() / "missing" / "x.lock"));
}

TEST_CASE("fs: state directory") {
    const auto dir = fs::state_dir();
    REQUIRE(dir);  // в тестовом окружении HOME заданы
    CHECK(dir->filename() == "b3ed");
}

TEST_CASE("fs: create_new_file and rename_no_replace never overwrite") {
    test::TempDir dir;
    const auto a = dir.path() / "a.txt";
    const auto b = dir.path() / "b.txt";
    REQUIRE(fs::create_new_file(a));
    auto again = fs::create_new_file(a);
    REQUIRE_FALSE(again);
    CHECK(again.error().code == fs::kErrorExists);
    REQUIRE(fs::write_file_atomic(b, "keep me"));
    auto clash = fs::rename_no_replace(a, b);
    REQUIRE_FALSE(clash);
    CHECK(clash.error().code == fs::kErrorExists);
    CHECK(slurp(b) == "keep me");
    REQUIRE(fs::rename_no_replace(a, dir.path() / "c.txt"));
    CHECK_FALSE(stdfs::exists(a));
    stdfs::create_directories(dir.path() / "d" / "e");
    REQUIRE(fs::rename_no_replace(dir.path() / "d", dir.path() / "f"));  // каталоги тоже
    CHECK(stdfs::is_directory(dir.path() / "f" / "e"));
}

TEST_CASE("fs: move to trash (freedesktop layout)") {
    test::TempDir dir;
    const auto data = dir.path() / "data";
    // NOLINTBEGIN(concurrency-mt-unsafe): тест, окружение меняется до потоков проверки
    const char* old = std::getenv("XDG_DATA_HOME");
    const std::string saved = old ? old : "";
    ::setenv("XDG_DATA_HOME", data.c_str(), 1);
    const auto file = dir.path() / "doomed file.txt";
    REQUIRE(fs::write_file_atomic(file, "1"));
    REQUIRE(fs::move_to_trash(file));
    CHECK_FALSE(stdfs::exists(file));
    CHECK(slurp(data / "Trash" / "files" / "doomed file.txt") == "1");
    const std::string info = slurp(data / "Trash" / "info" / "doomed file.txt.trashinfo");
    CHECK(info.starts_with("[Trash Info]\nPath="));
    CHECK(info.find("doomed%20file.txt\n") != std::string::npos);
    CHECK(info.find("DeletionDate=") != std::string::npos);
    // То же имя ещё раз — рядом, не поверх.
    REQUIRE(fs::write_file_atomic(file, "2"));
    REQUIRE(fs::move_to_trash(file));
    CHECK(slurp(data / "Trash" / "files" / "doomed file.txt.2") == "2");
    stdfs::create_directories(dir.path() / "dir" / "sub");
    REQUIRE(fs::move_to_trash(dir.path() / "dir"));
    CHECK(stdfs::is_directory(data / "Trash" / "files" / "dir" / "sub"));
    CHECK_FALSE(fs::move_to_trash(dir.path() / "missing"));
    if (old) {
        ::setenv("XDG_DATA_HOME", saved.c_str(), 1);
    } else {
        ::unsetenv("XDG_DATA_HOME");
    }
    // NOLINTEND(concurrency-mt-unsafe)
}

TEST_CASE("fs: revisions distinguish missing files, regular files and metadata errors") {
    test::TempDir dir;
    const auto path = dir.path() / "revision.txt";
    const auto missing = fs::file_revision(path);
    REQUIRE(missing);
    CHECK_FALSE(*missing);
    CHECK_FALSE(fs::file_revision(dir.path()));
    REQUIRE(fs::write_file_atomic(path, "original"));
    const auto before = fs::file_revision(path);
    REQUIRE(before);
    REQUIRE(*before);
    CHECK((**before).size() <= 512);
    REQUIRE(fs::read_file(path));  // atime не должен вызывать ложный конфликт
    const auto read = fs::file_revision(path);
    REQUIRE(read);
    CHECK(*read == *before);
    const auto mtime = stdfs::last_write_time(path);
    REQUIRE(fs::write_file_atomic(path, "external"));
    stdfs::last_write_time(path, mtime);
    const auto replaced = fs::file_revision(path);
    REQUIRE(replaced);
    CHECK(*replaced != *before);
}

TEST_CASE("fs: revisions notice in-place changes with restored mtime and follow symlinks") {
    test::TempDir dir;
    const auto path = dir.path() / "revision.txt";
    REQUIRE(fs::write_file_atomic(path, "original"));
    const auto before = fs::file_revision(path);
    REQUIRE(before);
    const auto mtime = stdfs::last_write_time(path);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));  // отдельный тик ctime
    { std::ofstream(path, std::ios::binary) << "external"; }
    stdfs::last_write_time(path, mtime);
    const auto after = fs::file_revision(path);
    REQUIRE(after);
    CHECK(*after != *before);
    const auto link = dir.path() / "link.txt";
    stdfs::create_symlink(path.filename(), link);
    const auto linked = fs::file_revision(link);
    REQUIRE(linked);
    CHECK(*linked == *after);
    stdfs::remove(link);
    stdfs::create_symlink(link.filename(), link);
    CHECK_FALSE(fs::file_revision(link));
    CHECK_FALSE(fs::file_revision(path / "child"));  // ENOTDIR — ошибка пути
}
