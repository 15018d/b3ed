// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/edit_batch.hpp"

#include <doctest/doctest.h>

#include <fstream>

#include "tests/temp_dir.hpp"
#include "workspace/file_loader.hpp"
#include "workspace/workspace.hpp"

using namespace b3ed;

TEST_CASE("edit batch: all documents are checked before changing the first") {
    Workspace workspace;
    Buffer& a = workspace.new_untitled("old old");
    Buffer& b = workspace.new_untitled("old");
    std::vector<BufferEdit> batch{
        {&a, 0, {{{0, 3}, "new"}, {{4, 7}, "new"}}, SelectionSet(Selection::caret(7))},
        {&b, 0, {{{0, 3}, "new"}}, SelectionSet()},
    };
    b.document().set_read_only(true);
    CHECK_FALSE(apply_edit_batch(batch));
    CHECK(a.document().text().text() == "old old");
    CHECK_FALSE(a.document().can_undo());
    b.document().set_read_only(false);
    batch[1].version = 99;
    CHECK_FALSE(apply_edit_batch(batch));
    CHECK(a.document().text().text() == "old old");
    batch[1].version = 0;
    REQUIRE(apply_edit_batch(batch));
    CHECK(a.document().text().text() == "new new");
    CHECK(b.document().text().text() == "new");
    REQUIRE(a.document().undo());
    CHECK(a.document().text().text() == "old old");
    CHECK(b.document().text().text() == "new");
    CHECK_FALSE(a.document().can_undo());
}

TEST_CASE("edit batch: duplicates, overlapping ranges and disk conflicts do not partially apply") {
    Workspace workspace;
    Buffer& a = workspace.new_untitled("old");
    Buffer& b = workspace.new_untitled("old");
    std::vector<BufferEdit> batch{{&a, 0, {{{0, 3}, "new"}}, SelectionSet()},
                                  {&a, 0, {{{0, 3}, "new"}}, SelectionSet()}};
    CHECK_FALSE(apply_edit_batch(batch));
    batch[1].buffer = &b;
    batch[1].replacements.push_back({{1, 2}, "bad"});
    CHECK_FALSE(apply_edit_batch(batch));
    CHECK(a.document().text().text() == "old");
    test::TempDir dir;
    const auto path = dir.path() / "x.c";
    std::ofstream(path) << "old";
    auto opened = workspace.open(path);
    REQUIRE(opened);
    batch[1] = {opened->buffer, 0, {{{0, 3}, "new"}}, SelectionSet()};
    const auto time = std::filesystem::last_write_time(path);
    std::ofstream(path) << "external";
    std::filesystem::last_write_time(path, time + std::chrono::seconds(2));
    CHECK_FALSE(apply_edit_batch(batch));
    CHECK(a.document().text().text() == "old");
}

namespace {
FileLoader::Ready wait(FileLoader& loader) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < limit) {
        if (auto ready = loader.take()) return std::move(*ready);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    FAIL("file loading timed out");
    return {0, Error{0, "timeout"}};
}
}  // namespace

TEST_CASE("file loader: unopened files are loaded off-thread without mutating the workspace") {
    test::TempDir dir;
    const auto path = dir.path() / "x.c";
    std::ofstream(path, std::ios::binary) << "old\r\n";
    std::atomic<int> notified{0};
    FileLoader loader([&] { ++notified; });
    const auto sequence = loader.submit({path});
    auto ready = wait(loader);
    CHECK(ready.sequence == sequence);
    REQUIRE(ready.result);
    REQUIRE(ready.result->size() == 1);
    const Buffer& buffer = *ready.result->front();
    CHECK(buffer.document().text().text() == "old\n");
    CHECK(buffer.document().line_ending() == LineEnding::CRLF);
    CHECK_FALSE(buffer.is_modified());
    CHECK_FALSE(buffer.changed_on_disk());
}

TEST_CASE("file loader: cancellation, replacement, missing files and aliases") {
    test::TempDir dir;
    const auto path = dir.path() / "x.c";
    std::ofstream(path) << "old";
    FileLoader loader([] {});
    loader.submit({path});
    loader.cancel();
    const auto current = loader.submit({dir.path() / "missing.c"});
    auto ready = wait(loader);
    CHECK(ready.sequence == current);
    CHECK_FALSE(ready.result);
    loader.submit({path, path});
    ready = wait(loader);
    CHECK_FALSE(ready.result);
    const auto binary = dir.path() / "data.bin";
    std::ofstream(binary, std::ios::binary).write("data\0\0\0\0", 8);
    loader.submit({path, binary});
    ready = wait(loader);
    CHECK_FALSE(ready.result);
    loader.submit({path});
    ready = wait(loader);
    REQUIRE(ready.result);
    CHECK(ready.result->size() == 1);
}

TEST_CASE("file loader: navigation can keep load warnings while edit loading still rejects them") {
    test::TempDir dir;
    const auto path = dir.path() / "binary.c";
    std::ofstream(path, std::ios::binary).write("data\0\0\0\0", 8);
    FileLoader strict([] {});
    strict.submit({path});
    CHECK_FALSE(wait(strict).result);
    FileLoader navigation([] {}, FileLoader::WarningPolicy::kAllow);
    navigation.submit({path});
    auto ready = wait(navigation);
    REQUIRE(ready.result);
    REQUIRE(ready.result->size() == 1);
    const Buffer& buffer = *ready.result->front();
    CHECK_FALSE(buffer.load_warning().empty());
    CHECK(buffer.document().text().text() == std::string("data\0\0\0\0", 8));
    CHECK_FALSE(buffer.is_modified());
}
