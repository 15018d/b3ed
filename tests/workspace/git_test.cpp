// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <string>
#include <thread>

#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "tests/temp_dir.hpp"
#include "workspace/git.hpp"

using namespace b3ed;
using namespace b3ed::git;

TEST_CASE("git: porcelain parsing") {
    const std::string blame =
        "1111111111111111111111111111111111111111 1 1 2\n"
        "author Ann\nauthor-mail <a@x>\nauthor-time 1700000000\nauthor-tz +0000\nsummary First commit\nfilename f.txt\n"
        "\tline one\n"
        "1111111111111111111111111111111111111111 2 2\n"
        "\tline two\n"
        "0000000000000000000000000000000000000000 3 3 1\n"
        "author Not Committed Yet\nauthor-time 1700000500\nsummary Version of f.txt from f.txt\nfilename f.txt\n"
        "\tnew line\n";
    const auto lines = parse_blame(blame, 3);
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].author == "Ann");
    CHECK(lines[1].author == "Ann");  // метаданные — только у первой строки коммита
    CHECK(lines[1].summary == "First commit");
    CHECK(lines[1].time == 1700000000);
    CHECK_FALSE(lines[1].uncommitted);
    CHECK(lines[2].uncommitted);

    using namespace std::string_literals;
    const auto st = parse_status(" M src/a.c\0?? new/\0!! build/\0A  added.h\0R  to.c\0from.c\0UU c.c\0 D gone.txt\0"s);
    REQUIRE(st.size() == 7);
    CHECK(st[0] == std::pair<std::string, FileStatus>{"src/a.c", FileStatus::kModified});
    CHECK(st[1] == std::pair<std::string, FileStatus>{"new/", FileStatus::kUntracked});
    CHECK(st[2] == std::pair<std::string, FileStatus>{"build/", FileStatus::kIgnored});
    CHECK(st[3].second == FileStatus::kAdded);
    CHECK(st[4] == std::pair<std::string, FileStatus>{"to.c", FileStatus::kAdded});  // старый путь пропущен
    CHECK(st[5].second == FileStatus::kConflict);
    CHECK(st[6].second == FileStatus::kDeleted);

    CHECK(relative_time(1000, 1000) == "just now");
    CHECK(relative_time(0, 3 * 86400) == "3 days ago");
    CHECK(relative_time(0, 3600) == "1 hour ago");
}

TEST_CASE("git: service against a real repository") {
    test::TempDir dir;
    const auto root = dir.path();
    const auto git = [&](std::vector<std::string> args) {
        args.insert(args.begin(), {"git", "-c", "user.name=Tester", "-c", "user.email=t@example.com",
                                   "-c", "commit.gpgsign=false", "-c", "init.defaultBranch=main"});
        return platform::run_process({.argv = std::move(args), .cwd = root});
    };
    auto init = git({"init", "-q"});
    if (!init || init->exit_code != 0) {
        MESSAGE("git is not available — skipping");
        return;
    }
    std::filesystem::create_directories(root / "src");
    REQUIRE(fs::write_file_atomic(root / "src" / "a.txt", "one\r\ntwo\r\n"));
    REQUIRE(fs::write_file_atomic(root / ".gitignore", "build/\n"));
    REQUIRE(git({"add", "."}));
    REQUIRE(git({"commit", "-q", "-m", "Initial"})->exit_code == 0);
    REQUIRE(fs::write_file_atomic(root / "src" / "a.txt", "one\r\nTWO\r\n"));
    std::filesystem::create_directories(root / "build");
    REQUIRE(fs::write_file_atomic(root / "build" / "x.o", ""));
    REQUIRE(fs::write_file_atomic(root / "new.txt", ""));

    CHECK(find_root(root / "src" / "a.txt") == root);
    CHECK(find_root(root.parent_path()) != root);

    GitService service([] {});
    service.request_base(1, root / "src" / "a.txt", DiffBase::kIndex);
    service.request_base(2, root / "new.txt", DiffBase::kHead);
    const PieceTree text("one\nTWO\nthree\n");
    service.request_blame(1, root / "src" / "a.txt", text.snapshot(), LineEnding::CRLF, 7);
    service.request_status(root);
    GitService::Results got;
    for (int i = 0; i < 300 && got.statuses.empty(); ++i) {
        auto r = service.take();
        for (auto& b : r.bases) got.bases.push_back(std::move(b));
        for (auto& b : r.blames) got.blames.push_back(std::move(b));
        for (auto& s : r.statuses) got.statuses.push_back(std::move(s));
        if (got.statuses.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    REQUIRE(got.bases.size() == 2);
    CHECK(got.bases[0].text == std::optional<std::string>("one\ntwo\n"));  // CRLF → '\n', как в документе
    CHECK_FALSE(got.bases[1].text);  // не отслеживается
    REQUIRE(got.blames.size() == 1);
    CHECK(got.blames[0].version == 7);
    REQUIRE(got.blames[0].lines.size() == 4);
    CHECK(got.blames[0].lines[0].author == "Tester");
    CHECK(got.blames[0].lines[0].summary == "Initial");
    CHECK(got.blames[0].lines[1].uncommitted);
    CHECK(got.blames[0].lines[2].uncommitted);
    REQUIRE(got.statuses.size() == 1);
    const auto& e = got.statuses[0].entries;
    const auto has = [&](std::string p, FileStatus s) { return std::ranges::find(e, std::pair{p, s}) != e.end(); };
    CHECK(has("src/a.txt", FileStatus::kModified));
    CHECK(has("new.txt", FileStatus::kUntracked));
    CHECK(has("build/", FileStatus::kIgnored));

    // Одновременные первые запросы запускают одного работника и не теряют задания.
    GitService concurrent([] {});
    constexpr std::array<std::uint64_t, 4> ids{10, 11, 12, 13};
    std::barrier start(static_cast<std::ptrdiff_t>(ids.size() + 1));
    std::vector<std::jthread> submitters;
    for (const auto id : ids) submitters.emplace_back([&, id] {
        start.arrive_and_wait();
        concurrent.request_base(id, root / "src" / "a.txt", DiffBase::kIndex);
    });
    start.arrive_and_wait();
    submitters.clear();
    std::vector<GitService::BaseResult> bases;
    for (int i = 0; i < 300 && bases.size() < ids.size(); ++i) {
        auto ready = concurrent.take();
        REQUIRE(ready.error.empty());
        for (auto& base : ready.bases) bases.push_back(std::move(base));
        if (bases.size() < ids.size()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    REQUIRE(bases.size() == ids.size());
    for (const auto id : ids) {
        CHECK(std::ranges::count(bases, id, &GitService::BaseResult::buffer) == 1);
        const auto base = std::ranges::find(bases, id, &GitService::BaseResult::buffer);
        REQUIRE(base != bases.end());
        CHECK(base->text == std::optional<std::string>("one\ntwo\n"));
    }
}
