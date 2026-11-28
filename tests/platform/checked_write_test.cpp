// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Относительное сохранение проверяется в отдельном процессе, без смены cwd тестов.
#include <doctest/doctest.h>

#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;

TEST_CASE("checked write: a bare filename creates and replaces in the child cwd") {
    const test::TempDir dir;
    const auto executable = fs::executable_path();
    REQUIRE(executable);
    const auto result = platform::run_process({
        .argv = {fs::to_utf8(*executable), "--checked-write-relative"}, .cwd = dir.path(),
    });
    REQUIRE(result);
    INFO(result->err);
    REQUIRE(result->exit_code == 0);
    const auto text = fs::read_file(dir.path() / "relative.txt");
    REQUIRE(text);
    CHECK(*text == "replaced");
}

TEST_CASE("canonical paths: existing files and directories resolve, missing names fail") {
    const test::TempDir dir;
    const auto folder = fs::canonical_path(dir.path());
    REQUIRE(folder);
    CHECK(folder->is_absolute());
    CHECK(std::filesystem::equivalent(*folder, dir.path()));
    const auto path = dir.path() / fs::from_utf8("file é🙂.txt");
    REQUIRE(fs::write_file_atomic(path, "contents"));
    const auto file = fs::canonical_path(path);
    REQUIRE(file);
    CHECK(std::filesystem::equivalent(*file, path));
    CHECK_FALSE(fs::canonical_path(dir.path() / "missing"));
}
