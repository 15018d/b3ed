// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <atomic>
#include <condition_variable>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "workspace/file_filter.hpp"
#include "workspace/file_index.hpp"
#include "workspace/project_tree.hpp"

using namespace b3ed;

namespace {

void touch(const std::filesystem::path& p) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p) << "x";
}

std::vector<std::string> names(const std::vector<DirEntry>& entries) {
    std::vector<std::string> out;
    for (const auto& e : entries) out.push_back(e.name + (e.is_dir ? "/" : ""));
    return out;
}

std::vector<std::string> rows(ProjectTree& t) {
    std::vector<std::string> out;
    for (const ProjectTree::Node* n : t.rows()) out.push_back(std::string(static_cast<std::size_t>(n->depth) * 2, ' ') + n->name);
    return out;
}

}  // namespace

TEST_CASE("files: glob patterns") {
    CHECK(glob_match("*.o", "main.o"));
    CHECK_FALSE(glob_match("*.o", "main.obj"));
    CHECK(glob_match("*.o*", "main.obj"));
    CHECK(glob_match(".git", ".git"));
    CHECK(glob_match(".Trash-*", ".Trash-1000"));
    CHECK(glob_match("a?c", "abc"));
    CHECK(glob_match("a?c", "aжc"));  // '?' — целая кодовая точка, не байт
    CHECK_FALSE(glob_match("a?c", "ac"));
    CHECK(glob_match("*", ""));
    CHECK(glob_match("**x*", "abxcd"));
    CHECK_FALSE(glob_match("", "a"));
}

TEST_CASE("files: natural order") {
    CHECK(natural_compare("file2", "file10") < 0);
    CHECK(natural_compare("File10", "file9") > 0);
    CHECK(natural_compare("readme", "README") != 0);  // равны без регистра — но порядок стабилен
    CHECK(natural_compare("a", "a") == 0);
    CHECK(natural_compare("img007", "img7") != 0);
    CHECK(natural_compare("img007", "img8") < 0);
    CHECK(natural_compare("abc", "abcd") < 0);
    CHECK(natural_compare("Zeta", "alpha") > 0);  // без учёта регистра
}

TEST_CASE("files: directory listing sorts folders first and applies exclusions") {
    test::TempDir dir;
    touch(dir.path() / "b10.txt");
    touch(dir.path() / "b2.txt");
    touch(dir.path() / "Alpha.txt");
    touch(dir.path() / "main.o");
    touch(dir.path() / "src" / "x.cpp");
    touch(dir.path() / ".git" / "HEAD");
    const FileFilter filter{.folder_exclude = {".git"}, .file_exclude = {"*.o"}};
    auto list = list_directory(dir.path(), filter);
    REQUIRE(list);
    CHECK(names(*list) == std::vector<std::string>{"src/", "Alpha.txt", "b2.txt", "b10.txt"});
    CHECK_FALSE(list_directory(dir.path() / "missing"));
}

TEST_CASE("project tree: atomic saves keep the same visible rows before publication") {
    test::TempDir dir;
    const auto source = dir.path() / "source.txt";
    touch(source);
    touch(dir.path() / ".b3ed-local");
    ProjectTree tree(dir.path());
    const auto before = rows(tree);
    REQUIRE(before.size() == 3);
    auto writing = fs::AtomicFile::create(source);
    REQUIRE(writing);
    REQUIRE(writing->write("new text"));
    CHECK(std::ranges::distance(std::filesystem::directory_iterator(dir.path()),
                                std::filesystem::directory_iterator{}) == 3);
    REQUIRE(tree.refresh_directory(tree.root_path()));
    CHECK(rows(tree) == before);
    REQUIRE(writing->commit());
    CHECK(fs::read_file(source).value_or("") == "new text");

    const FileFilter filter;
    CHECK(filter.excluded(".file.b3ed-aB123x", false));
    CHECK(filter.excluded(".b3ed-1234-56", false));
    CHECK_FALSE(filter.excluded(".file.b3ed-ab-123", false));
    CHECK_FALSE(filter.excluded(".b3ed-1234-56-notes", false));
    CHECK_FALSE(filter.excluded("file.b3ed-aB123x", false));
}

TEST_CASE("files: typed path → directory and name prefix") {
    const std::filesystem::path base = "/work/proj";
    auto q = split_path_query("src/ma", base);
    CHECK(q.dir == std::filesystem::path("/work/proj/src"));
    CHECK(q.name == "ma");
    q = split_path_query("src/", base);
    CHECK(q.dir == std::filesystem::path("/work/proj/src"));
    CHECK(q.name.empty());
    q = split_path_query("../other/x", base);
    CHECK(q.dir == std::filesystem::path("/work/other"));
    CHECK(q.name == "x");
    q = split_path_query("main", base);
    CHECK(q.dir == base);
    CHECK(q.name == "main");
    q = split_path_query("/etc/ho", base);
    CHECK(q.dir == std::filesystem::path("/etc"));
    CHECK(q.name == "ho");
    q = split_path_query("/", base);
    CHECK(q.dir == std::filesystem::path("/"));
    if (const auto home = fs::home_dir()) {
        q = split_path_query("~/doc", base);
        CHECK(q.dir == home->lexically_normal());
        CHECK(q.name == "doc");
    }
}

TEST_CASE("project tree: lazy loading, rows, reveal, refresh keeps expansion") {
    test::TempDir dir;
    touch(dir.path() / "proj" / "src" / "app" / "main.cpp");
    touch(dir.path() / "proj" / "src" / "util.cpp");
    touch(dir.path() / "proj" / "README.md");
    touch(dir.path() / "proj" / "build" / "out.o");
    ProjectTree tree(dir.path() / "proj", FileFilter{.folder_exclude = {"build"}, .file_exclude = {}});
    CHECK(tree.root().name == "proj");
    CHECK(rows(tree) == std::vector<std::string>{"proj", "  src", "  README.md"});
    ProjectTree::Node* src = tree.rows()[1];
    CHECK_FALSE(src->loaded);  // ещё не раскрывали — не читали
    tree.toggle(*src);
    CHECK(rows(tree) == std::vector<std::string>{"proj", "  src", "    app", "    util.cpp", "  README.md"});

    ProjectTree::Node* main = tree.reveal(dir.path() / "proj" / "src" / "app" / "main.cpp");
    REQUIRE(main);
    CHECK(main->name == "main.cpp");
    CHECK(main->depth == 3);
    CHECK(tree.reveal(dir.path() / "elsewhere.txt") == nullptr);
    CHECK(tree.reveal(dir.path() / "proj" / "build" / "out.o") == nullptr);  // исключено

    // Новый файл появился — refresh видит его, раскрытые каталоги остаются раскрытыми.
    touch(dir.path() / "proj" / "src" / "app" / "new.cpp");
    std::filesystem::remove(dir.path() / "proj" / "README.md");
    const auto rev = tree.revision();
    tree.refresh();
    CHECK(tree.revision() != rev);
    CHECK(rows(tree) == std::vector<std::string>{"proj", "  src", "    app", "      main.cpp", "      new.cpp",
                                                 "    util.cpp"});
    // Фильтр поменялся (настройки) — дерево перечитано.
    tree.set_filter(FileFilter{.folder_exclude = {}, .file_exclude = {"*.cpp"}});
    CHECK(rows(tree) == std::vector<std::string>{"proj", "  build", "  src", "    app"});
    tree.collapse(tree.root());
    CHECK(rows(tree) == std::vector<std::string>{"proj"});
}

TEST_CASE("file index: background scan with exclusions, cancellation and stale results") {
    test::TempDir dir;
    touch(dir.path() / "src" / "main.cpp");
    touch(dir.path() / "src" / "deep" / "x.h");
    touch(dir.path() / "README.md");
    touch(dir.path() / ".git" / "HEAD");
    touch(dir.path() / "build" / "out.o");
    const FileFilter filter{.folder_exclude = {".git"}, .file_exclude = {"*.o"}};

    std::atomic<bool> cancelled{false};
    bool truncated = true;
    CHECK(FileIndex::scan(dir.path(), filter, cancelled, truncated) ==
          std::vector<std::string>{"README.md", "src/deep/x.h", "src/main.cpp"});
    CHECK_FALSE(truncated);
    cancelled = true;
    CHECK(FileIndex::scan(dir.path(), filter, cancelled, truncated).empty());

    std::mutex m;
    std::condition_variable cv;
    bool ready = false;
    FileIndex index([&] {
        const std::scoped_lock lock(m);
        ready = true;
        cv.notify_all();
    });
    index.rebuild(dir.path(), filter);
    CHECK(index.scanning());
    {
        std::unique_lock lock(m);
        REQUIRE(cv.wait_for(lock, std::chrono::seconds(5), [&] { return ready; }));
    }
    REQUIRE(index.poll());
    CHECK_FALSE(index.scanning());
    CHECK(index.files().size() == 3);
    CHECK_FALSE(index.poll());  // забирать больше нечего

    index.rebuild({}, filter);  // закрыли папку
    CHECK(index.files().empty());
}

TEST_CASE("project tree: refresh a single loaded directory") {
    test::TempDir dir;
    touch(dir.path() / "p" / "a.txt");
    touch(dir.path() / "p" / "sub" / "b.txt");
    ProjectTree tree(dir.path() / "p");
    CHECK(tree.loaded_directories() == std::vector<std::filesystem::path>{tree.root_path()});
    touch(dir.path() / "p" / "c.txt");
    CHECK_FALSE(tree.refresh_directory(dir.path() / "p" / "sub"));  // не загружен — не трогаем
    CHECK(tree.refresh_directory(tree.root_path()));
    CHECK(rows(tree) == std::vector<std::string>{"p", "  sub", "  a.txt", "  c.txt"});
}
