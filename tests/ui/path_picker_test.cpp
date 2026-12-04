// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>
#include <optional>
#include <string>
#include <vector>

#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "ui/path_picker.hpp"
#include "workspace/directory_listing.hpp"

using namespace b3ed;
using namespace b3ed::ui;

namespace {

void touch(const std::filesystem::path& p) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p) << "x";
}

std::vector<std::string> labels(const std::vector<QuickItem>& items) {
    std::vector<std::string> out;
    for (const auto& i : items) out.push_back(i.label);
    return out;
}

// Панель без окна: запрос, элементы, Enter и Tab — как в QuickPanel.
struct Picker {
    std::string query;
    std::optional<std::filesystem::path> picked;
    QuickPanelSpec spec;
    Picker(PathPickerMode mode, const std::filesystem::path& dir, std::string suggested = {}) {
        spec = make_path_picker({.mode = mode, .start_dir = dir, .suggested_name = std::move(suggested),
                                 .filter = {.folder_exclude = {".git"}, .file_exclude = {"*.o"}}},
                                [this](std::filesystem::path p) { picked = std::move(p); },
                                [this](std::string q) { query = std::move(q); });
        query = spec.initial_text;
    }
    std::vector<QuickItem> items() const {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        (void)spec.items(query);  // отправить запрос, прежде чем проверять готовность
        while (spec.empty_message() == "Reading folder..." && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            (void)spec.poll();
        }
        REQUIRE(spec.empty_message() != "Reading folder...");
        // Работник мог опубликовать результат между первым items и empty_message.
        // Строим список после готовности, не возвращаем прежний пустой снимок.
        return spec.items(query);
    }
    QuickAccept enter(std::size_t index = 0) {
        const auto list = items();
        return spec.on_accept(list.empty() ? nullptr : &list[index], query);
    }
    void tab(std::size_t index = 0) {
        const auto list = items();
        if (auto t = spec.on_complete(list[index], query)) query = *t;
    }
};

}  // namespace

TEST_CASE("path picker: open file — browse, filter, enter folders, go up") {
    test::TempDir dir;
    touch(dir.path() / "src" / "main.cpp");
    touch(dir.path() / "src" / "main.o");
    touch(dir.path() / ".git" / "HEAD");
    touch(dir.path() / "README.md");
    Picker p(PathPickerMode::kOpenFile, dir.path());
    CHECK(p.query == directory_query(dir.path()));
    CHECK(labels(p.items()) == std::vector<std::string>{"../", "src/", "README.md"});

    p.query += "rd";  // нечёткий поиск по имени в каталоге
    CHECK(labels(p.items()) == std::vector<std::string>{"README.md"});
    CHECK(p.enter() == QuickAccept::kClose);
    REQUIRE(p.picked);
    CHECK(*p.picked == dir.path() / "README.md");

    p.picked.reset();
    p.query = directory_query(dir.path()) + "sr";
    p.tab();  // Tab дополняет каталог
    CHECK(p.query == directory_query(dir.path() / "src"));
    CHECK(labels(p.items()) == std::vector<std::string>{"../", "main.cpp"});  // *.o скрыт
    CHECK(p.enter() == QuickAccept::kKeepOpen);  // "../" — вверх
    CHECK(p.query == directory_query(dir.path()));
    CHECK(p.enter(1) == QuickAccept::kKeepOpen);  // "src/" — войти
    CHECK(p.query == directory_query(dir.path() / "src"));
    CHECK_FALSE(p.picked);

    p.query += "new.txt";  // нет такого — откроется новым файлом
    CHECK(labels(p.items()) == std::vector<std::string>{"Open new.txt"});
    CHECK(p.enter() == QuickAccept::kClose);
    CHECK(*p.picked == dir.path() / "src" / "new.txt");
}

TEST_CASE("path picker: open folder offers the current folder first") {
    test::TempDir dir;
    touch(dir.path() / "a" / "x.txt");
    touch(dir.path() / "file.txt");
    Picker p(PathPickerMode::kOpenFolder, dir.path());
    CHECK(labels(p.items()) == std::vector<std::string>{"Open this folder", "../", "a/"});  // файлов нет
    CHECK(p.enter(2) == QuickAccept::kKeepOpen);
    CHECK(p.enter() == QuickAccept::kClose);
    REQUIRE(p.picked);
    CHECK(*p.picked == dir.path() / "a");
}

TEST_CASE("path picker: save as — typed name first, existing file marked") {
    test::TempDir dir;
    touch(dir.path() / "notes.txt");
    Picker p(PathPickerMode::kSaveFile, dir.path(), "untitled.txt");
    CHECK(p.query == directory_query(dir.path()) + "untitled.txt");
    auto items = p.items();
    REQUIRE_FALSE(items.empty());
    CHECK(items[0].label == "Save as untitled.txt");
    p.query = directory_query(dir.path()) + "notes.txt";
    items = p.items();
    CHECK(items[0].detail == "replaces the existing file");
    p.query = directory_query(dir.path()) + "n";  // совпадение с notes.txt не мешает сохранить «n»
    CHECK(p.enter() == QuickAccept::kClose);
    CHECK(*p.picked == dir.path() / "n");
}

#ifndef _WIN32
TEST_CASE("path picker: backslash belongs to the file or directory name") {
    test::TempDir dir;
    const auto folder = dir.path() / "src\\";
    touch(folder / "file\\.txt");
    Picker p(PathPickerMode::kOpenFile, dir.path());
    p.query = directory_query(dir.path()) + "src\\";
    REQUIRE(labels(p.items()) == std::vector<std::string>{"src\\/"});
    p.tab();
    CHECK(p.query == directory_query(dir.path()) + "src\\/");
    p.query += "file\\";
    REQUIRE(labels(p.items()) == std::vector<std::string>{"file\\.txt"});
    p.enter();
    CHECK(p.picked == folder / "file\\.txt");
}
#else
TEST_CASE("path picker: backslash navigates native Windows paths") {
    test::TempDir dir;
    touch(dir.path() / "src" / "file.txt");
    Picker p(PathPickerMode::kOpenFile, dir.path());
    p.query = fs::to_utf8(dir.path()) + "\\src\\file";
    REQUIRE(labels(p.items()) == std::vector<std::string>{"file.txt"});
    p.enter();
    CHECK(p.picked == dir.path() / "src" / "file.txt");
}
#endif

TEST_CASE("path picker: changes in the current folder refresh without navigation") {
    test::TempDir dir;
    touch(dir.path() / "before.txt");
    Picker p(PathPickerMode::kOpenFile, dir.path());
    REQUIRE(labels(p.items()) == std::vector<std::string>{"../", "before.txt"});
    touch(dir.path() / "after.txt");
    std::filesystem::remove(dir.path() / "before.txt");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::vector<std::string> current;
    while (std::chrono::steady_clock::now() < deadline) {
        if (p.spec.poll()) current = labels(p.items());
        if (current == std::vector<std::string>{"../", "after.txt"}) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(current == std::vector<std::string>{"../", "after.txt"});
}

TEST_CASE("path picker: save marks existing files even when excluded by the filter") {
    test::TempDir dir;
    touch(dir.path() / "existing.o");
    Picker p(PathPickerMode::kSaveFile, dir.path(), "existing.o");
    const auto items = p.items();
    REQUIRE(items.size() == 1);
    CHECK(items[0].detail == "replaces the existing file");
}

TEST_CASE("directory listing: stale reads are discarded and closing does not wait for I/O") {
    struct Gate {
        std::mutex mutex;
        std::condition_variable cv;
        bool entered = false;
        bool released = false;
        std::atomic<int> wakes{0};
    };
    test::TempDir dir;
    std::filesystem::create_directory(dir.path() / "first");
    std::filesystem::create_directory(dir.path() / "second");
    auto gate = std::make_shared<Gate>();
    auto listing = std::make_unique<DirectoryListing>(FileFilter{}, [gate] { ++gate->wakes; },
        [gate](const std::filesystem::path& path, const std::function<bool()>&) -> Result<std::vector<DirEntry>> {
            if (path.filename() == "first") {
                std::unique_lock lock(gate->mutex);
                gate->entered = true;
                gate->cv.notify_all();
                gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->released; });
            }
            return std::vector<DirEntry>{{fs::to_utf8(path.filename()), false}};
        });
    listing->request({dir.path() / "first", ""});
    {
        std::unique_lock lock(gate->mutex);
        REQUIRE(gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->entered; }));
    }
    REQUIRE_FALSE(listing->snapshot());
    SUBCASE("new query wins") {
        listing->request({dir.path() / "second", ""});
        {
            const std::scoped_lock lock(gate->mutex);
            gate->released = true;
            gate->cv.notify_all();
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!listing->snapshot() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const auto snapshot = listing->snapshot();
        REQUIRE(snapshot);
        CHECK(snapshot->query.dir == dir.path() / "second");
        REQUIRE(snapshot->entries.size() == 1);
        CHECK(snapshot->entries[0].name == "second");
    }
    SUBCASE("close cancels publication and wake callbacks") {
        const auto before = std::chrono::steady_clock::now();
        listing.reset();
        CHECK(std::chrono::steady_clock::now() - before < std::chrono::milliseconds(100));
        {
            const std::scoped_lock lock(gate->mutex);
            gate->released = true;
            gate->cv.notify_all();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(gate->wakes == 0);
    }
}

TEST_CASE("directory listing: enumeration limits and cancellation report errors") {
    test::TempDir dir;
    touch(dir.path() / "a");
    touch(dir.path() / "b");
    CHECK_FALSE(list_directory(dir.path(), {}, {.max_entries = 1}));
    CHECK_FALSE(list_directory(dir.path(), {}, {.max_bytes = 1}));
    CHECK_FALSE(list_directory(dir.path(), {}, {.cancelled = [] { return true; }}));
    CHECK(list_directory(dir.path())->size() == 2);
}

TEST_CASE("directory listing: abandoned blocked reads keep their quota until workers finish") {
    struct Gate {
        std::mutex mutex;
        std::condition_variable cv;
        int entered = 0;
        bool released = false;
    };
    test::TempDir dir;
    auto gate = std::make_shared<Gate>();
    const DirectoryListing::Read read = [gate](const auto&, const auto&) -> Result<std::vector<DirEntry>> {
        std::unique_lock lock(gate->mutex);
        ++gate->entered;
        gate->cv.notify_all();
        gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->released; });
        return std::vector<DirEntry>{};
    };
    std::vector<std::unique_ptr<DirectoryListing>> blocked;
    for (int i = 0; i < 4; ++i) {
        auto listing = std::make_unique<DirectoryListing>(FileFilter{}, nullptr, read);
        listing->request({dir.path(), ""});
        blocked.push_back(std::move(listing));
        std::unique_lock lock(gate->mutex);
        REQUIRE(gate->cv.wait_for(lock, std::chrono::seconds(5), [&] { return gate->entered == i + 1; }));
    }
    blocked.clear();
    DirectoryListing refused({}, nullptr, read);
    refused.request({dir.path(), ""});
    const auto snapshot = refused.snapshot();
    REQUIRE(snapshot);
    CHECK(snapshot->error.find("Too many pending") != std::string::npos);
    {
        const std::scoped_lock lock(gate->mutex);
        gate->released = true;
        gate->cv.notify_all();
    }
    bool recovered = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        DirectoryListing fresh({}, nullptr);
        fresh.request({dir.path(), ""});
        while (!fresh.snapshot() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const auto result = fresh.snapshot();
        if (result && result->error.empty()) { recovered = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(recovered);
}
