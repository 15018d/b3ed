// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/project_search.hpp"

#include <doctest/doctest.h>

#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/document.hpp"
#include "core/utf8.hpp"
#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;

namespace {

void put(const std::filesystem::path& p, std::string_view text) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

// Запустить поиск и дождаться конца; результаты — путь (относительно root) → строки (с 1).
std::map<std::string, std::vector<std::size_t>> run(
    const std::filesystem::path& root, const FindQuery& q, std::string_view where,
    std::map<std::filesystem::path, TextSnapshot> open = {},
    ProjectSearch::Stats* out_stats = nullptr, bool respect_gitignore = true) {
    std::mutex m;
    std::condition_variable cv;
    ProjectSearch search([&] { cv.notify_all(); });
    auto finder = Finder::create(q);
    REQUIRE(finder);
    search.start(std::move(*finder),
                 parse_where(where, root,
                             FileFilter{.folder_exclude = {".git"},
                                        .file_exclude = {},
                                        .respect_gitignore = respect_gitignore}),
                 std::move(open));
    std::map<std::string, std::vector<std::size_t>> out;
    ProjectSearch::Stats stats;
    for (int i = 0; i < 200 && !stats.done; ++i) {
        for (auto& fh : search.take(&stats)) {
            auto& lines = out[fh.path.lexically_relative(root).generic_string()];
            for (const auto& h : fh.hits) lines.push_back(h.line + 1);
        }
        std::unique_lock lock(m);
        cv.wait_for(lock, std::chrono::milliseconds(20));
    }
    REQUIRE(stats.done);
    for (auto& fh : search.take()) {
        auto& lines = out[fh.path.lexically_relative(root).generic_string()];
        for (const auto& h : fh.hits) lines.push_back(h.line + 1);
    }
    if (out_stats) *out_stats = stats;
    return out;
}

}  // namespace

TEST_CASE("project search: where field") {
    const auto s = parse_where(" src, *.cpp , -*.min.js, -build/ ", "/p", {});
    CHECK(s.roots == std::vector<std::filesystem::path>{"/p/src"});
    CHECK(s.include == std::vector<std::string>{"*.cpp"});
    CHECK(s.exclude == std::vector<std::string>{"*.min.js", "build"});
    CHECK(parse_where("", "/p", {}).roots == std::vector<std::filesystem::path>{"/p"});
    CHECK(parse_where("", "", {}).roots.empty());
    CHECK(parse_where("-build\\", "/p", {}).exclude == std::vector<std::string>{"build\\"});
}

TEST_CASE("project search: files, exclusions, binary files, open buffers win over disk") {
    test::TempDir dir;
    const auto root = dir.path();
    put(root / "a.cpp", "int needle = 1;\nno\nneedle();\n");
    put(root / "src" / "b.h", "// Needle\n");
    put(root / "build" / "gen.cpp", "needle\n");
    put(root / ".git" / "x", "needle\n");
    put(root / "data.bin", std::string("needle\0\0\0binary", 16));
    put(root / "open.txt", "on disk: nothing\n");

    ProjectSearch::Stats stats;
    auto r = run(root, {.pattern = "needle"}, "", {}, &stats);
    CHECK(r["a.cpp"] == std::vector<std::size_t>{1, 3});
    CHECK(r["src/b.h"] == std::vector<std::size_t>{1});  // без учёта регистра
    CHECK(r.contains("build/gen.cpp"));
    CHECK_FALSE(r.contains(".git/x"));     // исключено настройками
    CHECK_FALSE(r.contains("data.bin"));   // бинарный
    CHECK(stats.hits == 4);
    CHECK(stats.files_matched == 3);
    CHECK(stats.files_searched == 4);
    CHECK(stats.skipped_binary == 1);
    CHECK(stats.errors == 0);
    REQUIRE(stats.issues.size() == 1);
    CHECK(stats.issues.front().message == "Binary file skipped");

    r = run(root, {.pattern = "needle", .case_sensitive = true}, "*.cpp, -build");
    CHECK(r.size() == 1);
    CHECK(r.contains("a.cpp"));

    // Несохранённые правки открытого файла: ищем в памяти, а не на диске.
    const Document unsaved("needle in memory\n", LineEnding::LF);
    r = run(root, {.pattern = "needle"}, "open.txt", {{root / "open.txt", unsaved.snapshot()}});
    CHECK(r["open.txt"] == std::vector<std::size_t>{1});

    // Без папки — только открытые файлы.
    r = run({}, {.pattern = "memory"}, "", {{root / "open.txt", unsaved.snapshot()}});
    CHECK(r.size() == 1);
}

TEST_CASE("project search: matching failures discard that file and preserve other results") {
    test::TempDir dir;
    put(dir.path() / "a_good.txt", "needle\n");
    put(dir.path() / "b_bad.txt", "needle\n" + std::string(100, 'a') + "!");
    ProjectSearch::Stats stats;
    const auto result = run(
        dir.path(), {.pattern = "(*LIMIT_MATCH=100)(*NO_START_OPT)(needle|(a+)+$)", .regex = true},
        "", {}, &stats);
    REQUIRE(result.size() == 1);
    CHECK(result.contains("a_good.txt"));
    CHECK(stats.files_searched == 1);
    CHECK(stats.files_matched == 1);
    CHECK(stats.hits == 1);
    CHECK(stats.errors == 1);
    REQUIRE(stats.issues.size() == 1);
    CHECK(stats.issues.front().error);
    CHECK(stats.issues.front().path.ends_with("b_bad.txt"));
    CHECK(stats.issues.front().message.find("regex matching failed") != std::string::npos);
}

TEST_CASE("project search: overlapping roots search each file and directory once") {
    test::TempDir dir;
    put(dir.path() / "src" / "a.txt", "needle\n");
    put(dir.path() / "src" / "lib" / "b.txt", "needle\nneedle\n");
    put(dir.path() / "src" / "lib" / "binary.dat", std::string("\0binary", 7));
    const Document unsaved("needle in memory\n");
    for (const std::string where : {"src, src/, src/lib, src/lib/b.txt",
                                   "src/lib/b.txt, src/lib/, src, src/lib"}) {
        CAPTURE(where);
        ProjectSearch::Stats stats;
        const auto result = run(dir.path(), {.pattern = "needle"}, where,
                                {{dir.path() / "src" / "a.txt", unsaved.snapshot()}}, &stats);
        CHECK(result == std::map<std::string, std::vector<std::size_t>>{
                            {"src/a.txt", {1}}, {"src/lib/b.txt", {1, 2}}});
        CHECK(stats.hits == 3);
        CHECK(stats.files_matched == 2);
        CHECK(stats.files_searched == 2);
        CHECK(stats.skipped_binary == 1);
        CHECK(stats.errors == 0);
        CHECK(stats.issues.size() == 1);
    }
}

TEST_CASE("project search: duplicate roots do not falsely exceed the match cap") {
    test::TempDir dir;
    put(dir.path() / "many.txt", std::string(ProjectSearch::kMaxHits, 'a'));
    ProjectSearch::Stats stats;
    const auto result = run(dir.path(), {.pattern = "a"}, "many.txt, many.txt", {}, &stats);
    CHECK_FALSE(stats.truncated);
    CHECK(stats.hits == ProjectSearch::kMaxHits);
    CHECK(stats.files_searched == 1);
    REQUIRE(result.size() == 1);
    CHECK(result.at("many.txt").size() == ProjectSearch::kMaxHits);
}

TEST_CASE(
    "project search: missing roots report errors and open snapshots override missing disk files") {
    test::TempDir dir;
    const auto path = dir.path() / "missing.txt";
    ProjectSearch::Stats stats;
    CHECK(run(dir.path(), {.pattern = "needle"}, "missing.txt", {}, &stats).empty());
    CHECK(stats.errors == 1);
    CHECK(stats.files_searched == 0);
    REQUIRE(stats.issues.size() == 1);
    CHECK(stats.issues.front().path == fs::to_utf8(path));
    const Document doc("needle\n", LineEnding::LF);
    const auto result =
        run(dir.path(), {.pattern = "needle"}, "missing.txt", {{path, doc.snapshot()}}, &stats);
    CHECK(result.contains("missing.txt"));
    CHECK(stats.files_searched == 1);
    CHECK(stats.errors == 0);
    CHECK(stats.issues.empty());
}

TEST_CASE(
    "project search: read limits and binary skips are visible and excluded files remain quiet") {
    test::TempDir dir;
    const auto big = dir.path() / "big.txt";
    put(big, "needle");
    std::filesystem::resize_file(big, ProjectSearch::kMaxFileSize + 1);
    put(dir.path() / "binary.dat", std::string("needle\0binary", 13));
    put(dir.path() / "good.txt", "needle\n");
    ProjectSearch::Stats stats;
    const auto result = run(dir.path(), {.pattern = "needle"}, "", {}, &stats);
    CHECK(result.size() == 1);
    CHECK(stats.skipped_large == 1);
    CHECK(stats.skipped_binary == 1);
    CHECK(stats.errors == 0);
    CHECK(stats.files_searched == 1);
    CHECK(stats.issues.size() == 2);
    CHECK(run(dir.path(), {.pattern = "needle"}, "-big.txt, -binary.dat", {}, &stats).size() == 1);
    CHECK(stats.skipped_binary == 0);
    CHECK(stats.skipped_large == 0);
    CHECK(stats.issues.empty());
}

TEST_CASE("project search: diagnostics are bounded, single-line UTF-8 and prioritize errors") {
    test::TempDir dir;
    for (std::size_t i = 0; i < ProjectSearch::kMaxIssues + 10; ++i)
        put(dir.path() / ("binary" + std::to_string(i)), std::string("\0binary", 7));
    ProjectSearch::Stats stats;
    CHECK(run(dir.path(), {.pattern = "needle"}, "., missing\nline", {}, &stats).empty());
    CHECK(stats.skipped_binary == ProjectSearch::kMaxIssues + 10);
    CHECK(stats.errors == 1);
    REQUIRE(stats.issues.size() == ProjectSearch::kMaxIssues);
    CHECK(stats.omitted_issues == 11);
    CHECK(stats.issues.front().error);
    CHECK(stats.issues.front().path.ends_with("missing\\nline"));
    std::string huge;
    for (int i = 0; i < 1000; ++i) huge += "é🙂";
    CHECK(run(dir.path(), {.pattern = "needle"}, huge, {}, &stats).empty());
    REQUIRE(stats.issues.size() == 1);
    CHECK(stats.issues.front().path.size() <= 1024);
    CHECK(utf8::is_valid(stats.issues.front().path));
    CHECK(stats.issues.front().message.size() <= 512);
    CHECK(utf8::is_valid(stats.issues.front().message));
    CHECK(stats.issues.front().path.ends_with("..."));
}

TEST_CASE(
    "project search: cancellation remains an error result and never masquerades as no matches") {
    const Document doc("needle", LineEnding::LF);
    const auto finder = Finder::create({.pattern = "needle"});
    REQUIRE(finder);
    std::stop_source stop;
    stop.request_stop();
    const auto result =
        ProjectSearch::search_text(*finder, doc.snapshot(), 100, nullptr, stop.get_token());
    CHECK_FALSE(result);
}

TEST_CASE(
    "project search: directory links and dangling links are reported without following cycles") {
    test::TempDir dir;
    put(dir.path() / "good.txt", "needle\n");
    if (!test::create_test_symlink(".", dir.path() / "loop", true)) {
        MESSAGE("Symlink creation is unavailable in this environment");
        return;
    }
    if (!test::create_test_symlink("missing", dir.path() / "dangling")) {
        MESSAGE("Symlink creation is unavailable in this environment");
        return;
    }
    ProjectSearch::Stats stats;
    CHECK(run(dir.path(), {.pattern = "needle"}, "", {}, &stats).size() == 1);
    CHECK(stats.skipped_other == 1);
    CHECK(stats.errors == 1);
    CHECK(stats.issues.size() == 2);
    CHECK(run(dir.path(), {.pattern = "needle"}, "-loop, -dangling", {}, &stats).size() == 1);
    CHECK(stats.skipped_other == 0);
    CHECK(stats.errors == 0);
    CHECK(stats.issues.empty());
}

TEST_CASE("project search: inaccessible files and directories report separate errors") {
    test::TempDir dir;
    const auto file = dir.path() / "unreadable.txt", folder = dir.path() / "hidden";
    put(file, "needle");
    put(folder / "nested.txt", "needle");
    put(dir.path() / "good.txt", "needle");
    struct Restore {
        std::filesystem::path file, folder;
        ~Restore() {
            std::filesystem::permissions(file, std::filesystem::perms::owner_all);
            std::filesystem::permissions(folder, std::filesystem::perms::owner_all);
        }
    } restore{file, folder};
    std::filesystem::permissions(file, std::filesystem::perms::none);
    std::filesystem::permissions(folder, std::filesystem::perms::none);
    if (fs::read_file_bounded(file, 1024)) {
        MESSAGE("Access checks bypassed by the current user");
        return;
    }
    ProjectSearch::Stats stats;
    CHECK(run(dir.path(), {.pattern = "needle"}, "", {}, &stats).size() == 1);
    CHECK(stats.errors == 2);
    CHECK(stats.files_searched == 1);
    CHECK(stats.issues.size() == 2);
}

TEST_CASE("project search: reaching the match cap is reported as an incomplete search") {
    test::TempDir dir;
    put(dir.path() / "a_many.txt", std::string(ProjectSearch::kMaxHits + 1, 'a'));
    put(dir.path() / "z_after.txt", "a");
    ProjectSearch::Stats stats;
    const auto result = run(dir.path(), {.pattern = "a", .case_sensitive = true}, "", {}, &stats);
    CHECK(stats.truncated);
    CHECK(stats.hits == ProjectSearch::kMaxHits);
    CHECK(stats.files_searched == 1);
    CHECK(stats.errors == 0);
    CHECK(stats.issues.empty());
    CHECK(result.size() == 1);
    CHECK(result.contains("a_many.txt"));
    CHECK_FALSE(result.contains("z_after.txt"));
}

TEST_CASE("project search: local and nested gitignore apply to disk and unsaved snapshots") {
    const test::TempDir dir;
    const auto root = dir.path();
    put(root / ".gitignore", "build/\n*.log\n");
    put(root / "build/output.txt", "needle");
    put(root / "src/.gitignore", "!keep.log\n");
    put(root / "src/keep.log", "needle");
    put(root / "src/hidden.log", "needle");
    put(root / "visible.txt", "needle");
    const std::map<std::filesystem::path, TextSnapshot> open{
        {root / "src/hidden.log", Document::from_bytes("unsaved needle").snapshot()}};
    const auto found = run(root, {.pattern = "needle"}, "", open);
    CHECK(found.size() == 2);
    CHECK(found.contains("src/keep.log"));
    CHECK(found.contains("visible.txt"));
    const auto nested = run(root, {.pattern = "needle"}, "src", open);
    CHECK(nested.size() == 1);
    CHECK(nested.contains("src/keep.log"));
    CHECK(run(root, {.pattern = "needle"}, "build", open).empty());
    const auto direct = run(root, {.pattern = "unsaved"}, "src/hidden.log", open);
    CHECK(direct.contains("src/hidden.log"));
    const auto all = run(root, {.pattern = "needle"}, "", open, nullptr, false);
    CHECK(all.size() == 4);
}

TEST_CASE("project search: excessive ignore rules are reported without hiding source files") {
    const test::TempDir dir;
    put(dir.path() / ".gitignore", std::string(4097, 'x'));
    put(dir.path() / "source.txt", "needle");
    ProjectSearch::Stats stats;
    const auto found = run(dir.path(), {.pattern = "needle"}, "", {}, &stats);
    CHECK(found.contains("source.txt"));
    CHECK(stats.errors == 1);
    REQUIRE(stats.issues.size() == 1);
    CHECK(stats.issues.front().path.ends_with(".gitignore"));
}
