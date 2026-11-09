// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/document.hpp"
#include "tests/temp_dir.hpp"
#include "workspace/project_search.hpp"

using namespace b3ed;

namespace {

void put(const std::filesystem::path& p, std::string_view text) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

// Запустить поиск и дождаться конца; результаты — путь (относительно root) → строки (с 1).
std::map<std::string, std::vector<std::size_t>> run(const std::filesystem::path& root, const FindQuery& q,
                                                    std::string_view where,
                                                    std::map<std::filesystem::path, TextSnapshot> open = {},
                                                    ProjectSearch::Stats* out_stats = nullptr) {
    std::mutex m;
    std::condition_variable cv;
    ProjectSearch search([&] { cv.notify_all(); });
    auto finder = Finder::create(q);
    REQUIRE(finder);
    search.start(std::move(*finder), parse_where(where, root, FileFilter{.folder_exclude = {".git"}, .file_exclude = {}}),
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
