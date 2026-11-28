// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <filesystem>
#include <string>

#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "workspace/file_ops.hpp"
#include "workspace/workspace.hpp"

using namespace b3ed;
namespace stdfs = std::filesystem;

TEST_CASE("file ops: typed names") {
#ifdef _WIN32
    const stdfs::path base = "C:/p/src";
#else
    const stdfs::path base = "/p/src";
#endif
    CHECK(file_ops::resolve_name(base, "a.txt").value() == base / "a.txt");
    CHECK(file_ops::resolve_name(base, "  sub/b.txt ").value() == base / "sub/b.txt");
    CHECK(file_ops::resolve_name(base, "../c.txt").value() == base.parent_path() / "c.txt");
    CHECK(file_ops::resolve_name(base, "dir/").value() == base / "dir");
#ifdef _WIN32
    CHECK(file_ops::resolve_name(base, "D:/abs/d.txt").value() == stdfs::path("D:/abs/d.txt"));
    CHECK(file_ops::resolve_name(base, "dir\\").value() == base / "dir");
    CHECK_FALSE(file_ops::resolve_name(base, R"(a<>:"|?*)"));
    CHECK_FALSE(file_ops::resolve_name(base, "a:stream"));
    CHECK_FALSE(file_ops::resolve_name(base, "C:/a:stream"));
#else
    CHECK(file_ops::resolve_name(base, "/abs/d.txt").value() == stdfs::path("/abs/d.txt"));
    CHECK(file_ops::resolve_name(base, "dir\\").value() == base / "dir\\");
    CHECK(file_ops::resolve_name(base, R"(a<>:"|?*)").value() == base / R"(a<>:"|?*)");
#endif
    CHECK_FALSE(file_ops::resolve_name(base, ""));
    CHECK_FALSE(file_ops::resolve_name(base, "   "));
    CHECK_FALSE(file_ops::resolve_name(base, ".."));
    CHECK_FALSE(file_ops::resolve_name(base, "x/.."));
    CHECK_FALSE(file_ops::resolve_name(base, std::string_view("a\0b", 3)));
}

TEST_CASE("file ops: create, duplicate, move — never overwrite") {
    test::TempDir dir;
    const stdfs::path root = dir.path();
    REQUIRE(file_ops::create_file(root / "deep" / "new.txt"));  // недостающие каталоги — создаются
    CHECK(stdfs::is_regular_file(root / "deep" / "new.txt"));
    CHECK(file_ops::create_file(root / "deep" / "new.txt").error().code == fs::kErrorExists);
    REQUIRE(file_ops::create_folder(root / "f1" / "f2"));
    CHECK(file_ops::create_folder(root / "f1").error().code == fs::kErrorExists);

    REQUIRE(fs::write_file_atomic(root / "a.txt", "A"));
    CHECK(file_ops::copy_name(root / "a.txt") == root / "a copy.txt");
    REQUIRE(file_ops::duplicate(root / "a.txt", file_ops::copy_name(root / "a.txt")));
    CHECK(file_ops::copy_name(root / "a.txt") == root / "a copy 2.txt");
    CHECK(fs::read_file(root / "a copy.txt").value() == "A");
    CHECK(file_ops::copy_name(root / "f1") == root / "f1 copy");
    REQUIRE(file_ops::duplicate(root / "f1", root / "f1 copy"));
    CHECK(stdfs::is_directory(root / "f1 copy" / "f2"));
    CHECK_FALSE(file_ops::duplicate(root / "f1", root / "f1" / "inner"));  // в себя — нельзя

    CHECK(file_ops::move(root / "a.txt", root / "a copy.txt").error().code == fs::kErrorExists);
    CHECK(fs::read_file(root / "a copy.txt").value() == "A");
    REQUIRE(file_ops::move(root / "a.txt", root / "moved" / "b.txt"));
    CHECK(fs::read_file(root / "moved" / "b.txt").value() == "A");
    CHECK_FALSE(file_ops::move(root / "f1", root / "f1" / "f2" / "x"));
    REQUIRE(file_ops::move(root / "moved", root / "moved"));  // на себя — ничего
}

TEST_CASE("file ops: open buffers follow moved files and folders") {
    CHECK(file_ops::relocated("/p/a/x.txt", "/p/a", "/p/b") == stdfs::path("/p/b/x.txt"));
    CHECK(file_ops::relocated("/p/a", "/p/a", "/p/b") == stdfs::path("/p/b"));
    CHECK_FALSE(file_ops::relocated("/p/ab/x.txt", "/p/a", "/p/b"));  // по компонентам, не по строке
    CHECK_FALSE(file_ops::relocated("/q/x.txt", "/p/a", "/p/b"));

    test::TempDir dir;
    stdfs::create_directories(dir.path() / "src");
    REQUIRE(fs::write_file_atomic(dir.path() / "src" / "m.c", "int x;"));
    Workspace ws;
    Buffer& b = *ws.open(dir.path() / "src" / "m.c").value().buffer;
    Buffer& other = ws.new_untitled();
    REQUIRE(file_ops::move(dir.path() / "src", dir.path() / "lib"));
    const auto moved = ws.relocate(dir.path() / "src", dir.path() / "lib");
    CHECK(moved == std::vector<Buffer*>{&b});
    CHECK(b.path() == dir.path() / "lib" / "m.c");
    CHECK_FALSE(b.changed_on_disk());  // тот же файл — не «изменён снаружи»
    CHECK_FALSE(other.path());
}
