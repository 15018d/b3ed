// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/ignore_files.hpp"

#include <doctest/doctest.h>

#include <condition_variable>
#include <fstream>
#include <set>

#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "tests/temp_dir.hpp"
#include "workspace/file_index.hpp"

using namespace b3ed;
using namespace std::chrono_literals;
namespace {
void put(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}
bool ignored(std::string_view patterns, std::string_view path, bool directory = false) {
    const auto base = std::filesystem::temp_directory_path() / "b3ed-ignore-pattern";
    auto rules = IgnoreFiles::parse(base, patterns);
    REQUIRE(rules);
    IgnoreFiles ignores({});
    auto parent = base;
    const auto relative = fs::from_utf8(path);
    for (const auto& component : relative.parent_path()) {
        parent /= component;
        if (ignores.excluded(*rules, parent, true)) return true;
    }
    return ignores.excluded(*rules, base / relative, directory);
}
}  // namespace

TEST_CASE("gitignore: comments, escaping, whitespace and last matching rule") {
    CHECK(ignored("*.log\n!keep.log\n", "file.log"));
    CHECK_FALSE(ignored("*.log\n!keep.log\n", "keep.log"));
    CHECK(ignored("!keep.log\n*.log\n", "keep.log"));
    CHECK_FALSE(ignored("#literal\n", "#literal"));
    CHECK(ignored("\\#literal\n\\!literal\n", "#literal"));
    CHECK(ignored("\\#literal\n\\!literal\n", "!literal"));
    CHECK(ignored("trailing   \nspace\\ \n", "trailing"));
    CHECK(ignored("trailing   \nspace\\ \n", "space "));
    CHECK_FALSE(ignored("trailing   \nspace\\ \n", "space"));
    CHECK(
        ignored("\xef\xbb\xbf"
                "*.log\r\n",
                "file.log"));
    CHECK_FALSE(ignored("dangling\\\n[invalid\n", "dangling"));
}

TEST_CASE("gitignore: directory boundaries, anchoring and parent pruning") {
    CHECK(ignored("cache/\n", "sub/cache/file"));
    CHECK_FALSE(ignored("cache/\n", "cache"));
    CHECK(ignored("cache/\n", "cache", true));
    CHECK_FALSE(ignored("/cache/\n", "sub/cache/file"));
    CHECK(ignored("src/cache\n", "src/cache/file"));
    CHECK_FALSE(ignored("src/cache\n", "other/src/cache/file"));
    CHECK(ignored("cache/\n!cache/keep.txt\n", "cache/keep.txt"));
    CHECK_FALSE(ignored("cache/*\n!cache/keep.txt\n", "cache/keep.txt"));
    CHECK(ignored("cache/*\n!cache/keep.txt\n", "cache/other.txt"));
}

TEST_CASE("gitignore: double stars, byte wildcards and bracket classes") {
    for (const auto* path : {"file", "a/file", "a/b/file"}) CHECK(ignored("**/file\n", path));
    for (const auto* path : {"a/file", "a/b/file", "a/b/c/file"})
        CHECK(ignored("a/**/file\n", path));
    CHECK_FALSE(ignored("a/**/file\n", "a/prefile"));
    CHECK_FALSE(ignored("a/*/file\n", "a/b/c/file"));
    CHECK(ignored("a/**\n", "a/b/c/file"));
    CHECK_FALSE(ignored("a/**\n", "a", true));
    CHECK(ignored("x[0-9][!a-c].tmp\n", "x2z.tmp"));
    CHECK_FALSE(ignored("x[0-9][!a-c].tmp\n", "x2a.tmp"));
    CHECK(ignored("[[:digit:]][[:alpha:]].tmp\n", "2x.tmp"));
    CHECK(ignored("?.one\n", "x.one"));
    CHECK_FALSE(ignored("?.one\n", "é.one"));
    CHECK(ignored("??.one\n", "é.one"));
    CHECK(ignored("*.log\n", "new\nline.log"));
}

TEST_CASE("gitignore: nested rules inherit parents and cannot revive a pruned directory") {
    const test::TempDir dir;
    put(dir.path() / ".gitignore", "*.log\ncache/\n");
    put(dir.path() / "src/.gitignore", "!keep.log\n/deep.txt\n");
    put(dir.path() / "src/keep.log", "text");
    put(dir.path() / "src/other.log", "text");
    put(dir.path() / "src/deep.txt", "text");
    put(dir.path() / "src/sub/deep.txt", "text");
    put(dir.path() / "cache/.gitignore", "!keep.log\n");
    put(dir.path() / "cache/keep.log", "text");
    IgnoreFiles ignore({});
    IgnoreFiles::Scope scope;
    CHECK_FALSE(ignore.root(dir.path(), dir.path() / "src", scope));
    CHECK_FALSE(ignore.excluded(scope, dir.path() / "src/keep.log", false));
    CHECK(ignore.excluded(scope, dir.path() / "src/other.log", false));
    CHECK(ignore.excluded(scope, dir.path() / "src/deep.txt", false));
    CHECK_FALSE(ignore.excluded(scope, dir.path() / "src/sub/deep.txt", false));
    CHECK(ignore.root(dir.path(), dir.path() / "cache", scope));
}

TEST_CASE("gitignore: index respects rules, settings exclusions and explicit opt out") {
    const test::TempDir dir;
    put(dir.path() / ".gitignore", "build/\n*.log\n!keep.log\n!hidden.txt\n");
    put(dir.path() / "src/a.txt", "text");
    put(dir.path() / "build/a.txt", "text");
    put(dir.path() / "other.log", "text");
    put(dir.path() / "keep.log", "text");
    put(dir.path() / "hidden.txt", "text");
    std::atomic<bool> cancelled{false};
    bool truncated = false;
    FileFilter filter{.file_exclude = {"hidden.txt"}};
    CHECK(FileIndex::scan(dir.path(), filter, cancelled, truncated) ==
          std::vector<std::string>{".gitignore", "keep.log", "src/a.txt"});
    CHECK_FALSE(truncated);
    filter.respect_gitignore = false;
    CHECK(FileIndex::scan(dir.path(), filter, cancelled, truncated) ==
          std::vector<std::string>{".gitignore", "build/a.txt", "keep.log", "other.log",
                                   "src/a.txt"});
    cancelled = true;
    CHECK(FileIndex::scan(dir.path(), filter, cancelled, truncated).empty());
}

TEST_CASE("gitignore: symlinked ignore files and excessive rules do not hide files") {
    const test::TempDir dir;
    put(dir.path() / "external", "*.txt\n");
    const auto project = dir.path() / "project";
    std::filesystem::create_directory(project);
    IgnoreFiles ignore({});
    if (test::create_test_symlink(dir.path() / "external", project / ".gitignore")) {
        CHECK_FALSE(ignore.enter(project));
        REQUIRE(std::filesystem::remove(project / ".gitignore"));
    }
    put(project / ".gitignore", std::string(4097, 'x'));
    int errors = 0;
    IgnoreFiles bounded({}, [&](const auto&, auto) { ++errors; });
    CHECK_FALSE(bounded.enter(project));
    CHECK(errors == 1);
    std::atomic<bool> cancelled{true};
    CHECK_FALSE(IgnoreFiles::parse(project, "*.txt", {}, [&] { return cancelled.load(); }));
}

TEST_CASE("gitignore: matching agrees with git check-ignore without consulting its index") {
    if (!platform::find_executable("git")) {
        MESSAGE("Git is unavailable; independent oracle skipped");
        return;
    }
    const test::TempDir dir;
    auto init = platform::run_process({.argv = {"git", "init", "-q"}, .cwd = dir.path()});
    REQUIRE(init);
    REQUIRE(init->exit_code == 0);
    put(dir.path() / "empty-excludes", "");
    const std::vector<std::string> patterns{"*.log",
                                            "*.log\n!keep.log",
                                            "/cache/",
                                            "cache/",
                                            "cache/*\n!cache/keep.log",
                                            "cache/\n!cache/keep.log",
                                            "**/file",
                                            "a/**/file",
                                            "a/*/file",
                                            "a/**",
                                            "a/**/",
                                            "a**/file",
                                            "a/**b/file",
                                            "***",
                                            "**/a/**/file",
                                            "[a-z]*",
                                            "[!a-c]*",
                                            "[]a]*",
                                            "[[:digit:]]*",
                                            "[[:space:]]*",
                                            "\\#literal",
                                            "\\!literal",
                                            "space\\ ",
                                            "space   ",
                                            "trailing\\",
                                            "[invalid",
                                            "?.log",
                                            "??.log",
                                            "file\\*",
                                            "file\\?",
                                            "a/***/file"};
    const std::vector<std::string> paths{"file",        "file.log",
                                         "keep.log",    "cache/keep.log",
                                         "cache/x.log", "src/cache/keep.log",
                                         "a/file",      "a/b/file",
                                         "a/b/c/file",  "a/bb/file",
                                         "a/xfile",     "a/file.log",
                                         "b/a/file",    "b/a/x/file",
                                         "a",           "cache",
                                         "x",           "z",
                                         "]x",          "2x",
                                         " x",          "#literal",
                                         "!literal",    "space",
                                         "space ",      "é.log",
                                         "xx.log",      "a.log",
                                         "a\n.log"};
    std::string input;
    std::vector<std::pair<std::string, bool>> expected;
    for (std::size_t i = 0; i < patterns.size(); ++i) {
        const auto base = dir.path() / std::to_string(i);
        put(base / ".gitignore", patterns[i] + "\n");
        for (const auto& path : paths)
            std::filesystem::create_directories((base / fs::from_utf8(path)).parent_path());
        for (const auto& path : paths) {
            const auto absolute = base / fs::from_utf8(path);
            const bool directory = std::filesystem::is_directory(absolute);
            IgnoreFiles ignore({});
            IgnoreFiles::Scope scope;
            const bool excluded_parent = ignore.root(base, absolute.parent_path(), scope);
            const bool excluded = excluded_parent || ignore.excluded(scope, absolute, directory);
            const auto name = std::to_string(i) + "/" + path;
            input += name;
            input.push_back('\0');
            expected.emplace_back(name, excluded);
        }
    }
    const auto output = platform::run_process(
        {.argv = {"git", "-c", "core.ignoreCase=false", "-c",
                  "core.excludesFile=" + fs::to_utf8(dir.path() / "empty-excludes"), "check-ignore",
                  "--no-index", "-z", "--stdin"},
         .cwd = dir.path()},
        input);
    REQUIRE(output);
    REQUIRE(output->exit_code <= 1);
    std::set<std::string> ignored_paths;
    for (std::size_t pos = 0; pos < output->out.size();) {
        const auto end = output->out.find('\0', pos);
        REQUIRE(end != std::string::npos);
        ignored_paths.insert(output->out.substr(pos, end - pos));
        pos = end + 1;
    }
    for (const auto& [path, excluded] : expected) {
        CAPTURE(path);
        CAPTURE(patterns[static_cast<std::size_t>(std::stoul(path))]);
        CHECK(excluded == ignored_paths.contains(path));
    }
}

TEST_CASE("file index: rebuild and cancel do not wait for an older scan") {
    std::mutex mutex;
    std::condition_variable condition;
    bool entered = false, released = false;
    std::jthread fallback([&] {
        std::unique_lock lock(mutex);
        condition.wait_for(lock, 3s, [&] { return released; });
        released = true;
        condition.notify_all();
    });
    FileIndex index([&] { condition.notify_all(); },
                    [&](const auto& root, const auto&, const auto&, bool& truncated) {
                        std::unique_lock lock(mutex);
                        if (root == std::filesystem::path("old")) {
                            entered = true;
                            condition.notify_all();
                            condition.wait(lock, [&] { return released; });
                        }
                        truncated = false;
                        return std::vector<std::string>{fs::to_utf8(root)};
                    });
    index.rebuild("old", {});
    {
        std::unique_lock lock(mutex);
        REQUIRE(condition.wait_for(lock, 3s, [&] { return entered; }));
    }
    // Работник освобождается только после возврата этих методов.
    const auto before = std::chrono::steady_clock::now();
    index.rebuild("new", {});
    CHECK(std::chrono::steady_clock::now() - before < 500ms);
    CHECK(index.scanning());
    {
        const std::scoped_lock lock(mutex);
        released = true;
        condition.notify_all();
    }
    {
        std::unique_lock lock(mutex);
        REQUIRE(condition.wait_for(lock, 3s, [&] { return index.poll(); }));
    }
    CHECK(index.files() == std::vector<std::string>{"new"});
    index.cancel();
    CHECK_FALSE(index.scanning());
}
