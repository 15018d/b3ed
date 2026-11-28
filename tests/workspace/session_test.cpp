// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "workspace/session.hpp"

using namespace b3ed;
namespace stdfs = std::filesystem;

TEST_CASE("sessions of folders: symlink aliases share the same session directory") {
    const test::TempDir dir;
    const auto folder = dir.path() / "project";
    stdfs::create_directory(folder);
    const auto alias = dir.path() / "alias";
    if (!test::create_test_symlink(folder, alias, true)) {
        MESSAGE("Symlink creation is unavailable in this environment"); return;
    }
    const auto session = session_dir(dir.path(), folder);
    CHECK(session == session_dir(dir.path(), alias));
    REQUIRE(write_last_session(dir.path(), alias));
    const auto last = read_last_session(dir.path());
    REQUIRE(last); REQUIRE(last->has_value());
    REQUIRE(stdfs::remove(alias));
    REQUIRE(stdfs::remove(folder));
    CHECK(session_dir(dir.path(), **last) == session);
}

namespace {

SessionText text(std::string key, std::string_view content) {
    const PieceTree tree(content);
    return SessionText{.key = std::move(key), .text = tree.snapshot()};
}

// Две группы рядом: в первой — файл с несохранёнными правками и безымянный, во второй — второй вид файла.
Session sample() {
    Session s;
    s.folder = "/home/u/project";
    s.sidebar_visible = true;
    s.sidebar_width = 300;
    SessionText t = text("k1", "edited\n");
    t.line_ending = LineEnding::CRLF;
    t.encoding = Encoding::Utf16LE;
    t.bom = true;
    t.disk_mtime = 12345;
    s.buffers.push_back({.path = "/home/u/project/a.cpp", .syntax = "cpp", .unsaved = std::move(t)});
    s.buffers.push_back({.path = std::nullopt, .syntax = {}, .unsaved = text("k2", "draft")});
    s.layout = {.row = true, .weights = {0.25, 0.75}, .children = {SessionLayout{}, SessionLayout{}}};
    s.groups.push_back({.views = {{.buffer = 0, .selections = {Selection::range(1, 3), Selection::caret(5)}, .primary = 1,
                                   .scroll_row = 10.5, .scroll_column = 2},
                                  {.buffer = 1, .selections = {Selection::caret(0)}}},
                        .active = 1});
    s.groups.push_back({.views = {{.buffer = 0, .selections = {Selection::caret(2)}}}, .active = 0});
    s.active_group = 1;
    s.recently_closed = {"/tmp/old.txt"};
    return s;
}

std::string slurp(const stdfs::path& p) {
    auto t = fs::read_file(p);
    REQUIRE(t);
    return *t;
}

std::size_t count_files(const stdfs::path& dir) {
    std::error_code ec;
    return static_cast<std::size_t>(std::distance(stdfs::directory_iterator(dir, ec), {}));
}

}  // namespace

TEST_CASE("session: JSON round trip keeps everything but the texts") {
    const Session s = sample();
    std::vector<std::string> warnings;
    auto back = session_from_json(json::parse(json::write(session_to_json(s))).value(), warnings);
    REQUIRE(back);
    CHECK(warnings.empty());
    CHECK(back->folder == s.folder);
    CHECK(back->sidebar_visible);
    CHECK(back->sidebar_width == 300);
    REQUIRE(back->buffers.size() == 2);
    CHECK(back->buffers[0].path == s.buffers[0].path);
    CHECK(back->buffers[0].syntax == "cpp");
    REQUIRE(back->buffers[0].unsaved);
    CHECK(back->buffers[0].unsaved->key == "k1");
    CHECK(back->buffers[0].unsaved->line_ending == LineEnding::CRLF);
    CHECK(back->buffers[0].unsaved->encoding == Encoding::Utf16LE);
    CHECK(back->buffers[0].unsaved->bom);
    CHECK(back->buffers[0].unsaved->disk_mtime == 12345);
    CHECK(back->buffers[0].unsaved->text.empty());  // текст — в отдельном файле
    CHECK_FALSE(back->buffers[1].path);
    CHECK(back->layout == s.layout);
    REQUIRE(back->groups.size() == 2);
    CHECK(back->groups[0].active == 1);
    REQUIRE(back->groups[0].views.size() == 2);
    const SessionView& v = back->groups[0].views[0];
    CHECK(v.selections == s.groups[0].views[0].selections);
    CHECK(v.primary == 1);
    CHECK(v.scroll_row == 10.5);
    CHECK(v.scroll_column == 2);
    CHECK(back->active_group == 1);
    CHECK(back->recently_closed == s.recently_closed);
}

TEST_CASE("session: damaged JSON is sanitized, not trusted") {
    std::vector<std::string> warnings;
    SUBCASE("unsupported version") {
        CHECK_FALSE(session_from_json(json::parse(R"({"version": 99})").value(), warnings));
        CHECK_FALSE(session_from_json(json::parse("[]").value(), warnings));
    }
    SUBCASE("unknown buffers, bad keys, layout that does not fit the groups") {
        auto s = session_from_json(json::parse(R"({
            "version": 1,
            "buffers": [ { "path": "/a" }, { "unsaved": { "key": "../../etc/passwd" } } ],
            "layout": { "row": false, "weights": [1, 1, 1], "children": [{}, {}, {}] },
            "groups": [ { "active": 2, "views": [ {"buffer": 7}, {"buffer": 0, "selections": [[1, 2], "x", [3]]}, {"buffer": 1} ] },
                        { "views": [] } ],
            "active_group": 5
        })").value(), warnings);
        REQUIRE(s);
        CHECK_FALSE(s->buffers[1].unsaved);  // ключ — не имя файла: не идём за пределы каталога
        REQUIRE(s->groups[0].views.size() == 2);
        CHECK(s->groups[0].active == 1);  // активной была третья вкладка — после отброса вторая
        CHECK(s->groups[0].views[0].selections == std::vector<Selection>{Selection::range(1, 2)});
        CHECK(s->active_group == 1);
        CHECK(s->layout.leaf_count() == 2);  // три листа на две группы — ровный ряд
        CHECK(s->layout.row);
        CHECK(warnings.size() == 3);
    }
    SUBCASE("weights are normalized, single-child nodes collapse") {
        auto s = session_from_json(json::parse(R"({
            "version": 1,
            "layout": { "children": [ { "row": false, "children": [{}, {}], "weights": [-1, 2] } ] },
            "groups": [ { "views": [] }, { "views": [] } ]
        })").value(), warnings);
        REQUIRE(s);
        CHECK_FALSE(s->layout.row);  // узел с одним ребёнком заменён ребёнком
        CHECK(s->layout.weights == std::vector<double>{0.5, 0.5});
    }
}

TEST_CASE("session: prune removes empty groups and unused buffers") {
    Session s;
    s.buffers.resize(3);
    s.buffers[2].path = "/c";
    // a | (пусто над c)
    s.layout = {.row = true,
                .weights = {0.5, 0.5},
                .children = {SessionLayout{}, SessionLayout{.row = false, .weights = {0.5, 0.5},
                                                           .children = {SessionLayout{}, SessionLayout{}}}}};
    s.groups = {{.views = {{.buffer = 0}}}, {}, {.views = {{.buffer = 2}}}};
    s.active_group = 2;
    prune_session(s);
    REQUIRE(s.groups.size() == 2);
    CHECK(s.layout.leaf_count() == 2);
    CHECK(s.layout.row);
    CHECK(s.layout.children[1].leaf());  // колонка из одного листа схлопнулась
    CHECK(s.active_group == 1);
    REQUIRE(s.buffers.size() == 2);  // буфер 1 без видов — прочь
    CHECK(s.buffers[1].path == stdfs::path("/c"));
    CHECK(s.groups[1].views[0].buffer == 1);

    Session empty;
    empty.groups = {{}, {}};
    empty.layout = {.row = true, .weights = {0.5, 0.5}, .children = {SessionLayout{}, SessionLayout{}}};
    prune_session(empty);
    CHECK(empty.groups.size() == 1);
    CHECK(empty.layout.leaf());
}

TEST_CASE("session store: texts as raw bytes, written once, removed when unreferenced") {
    test::TempDir dir;
    SessionStore store(dir.path());
    std::vector<std::string> warnings;
    auto none = store.load(warnings);
    REQUIRE(none);
    CHECK_FALSE(none->has_value());

    Session s = sample();
    const std::string raw = std::string("bad \xff utf-8\nline\n");
    s.buffers[1].unsaved = text("k2", raw);
    REQUIRE(store.save(s));
    CHECK(slurp(dir.path() / "buffers" / "k1.txt") == "edited\n");
    CHECK(slurp(dir.path() / "buffers" / "k2.txt") == raw);

    // Тот же ключ — текст не переписывается (ключ меняется вместе с содержимым).
    stdfs::remove(dir.path() / "buffers" / "k1.txt");
    REQUIRE(store.save(s));
    CHECK_FALSE(stdfs::exists(dir.path() / "buffers" / "k1.txt"));

    // Новое содержимое — новый ключ; старый текст удаляется после записи session.json.
    s.buffers[1].unsaved = text("k3", "v2");
    REQUIRE(store.save(s));
    CHECK_FALSE(stdfs::exists(dir.path() / "buffers" / "k2.txt"));
    CHECK(slurp(dir.path() / "buffers" / "k3.txt") == "v2");

    // Новый запуск: тексты загружаются, остатки прерванной записи удаляются, пропавший — предупреждение.
    { std::ofstream(dir.path() / "buffers" / "leftover.txt") << "x"; }
    SessionStore again(dir.path());
    auto loaded = again.load(warnings);
    REQUIRE(loaded);
    REQUIRE(loaded->has_value());
    const Session& l = **loaded;
    CHECK_FALSE(l.buffers[0].unsaved);  // k1.txt удалили выше
    REQUIRE(l.buffers[1].unsaved);
    CHECK(l.buffers[1].unsaved->text.text() == "v2");
    CHECK(warnings.size() == 1);
    CHECK_FALSE(stdfs::exists(dir.path() / "buffers" / "leftover.txt"));
    CHECK(count_files(dir.path() / "buffers") == 1);
}

TEST_CASE("session store: a corrupt session.json is reported and nothing is deleted") {
    test::TempDir dir;
    stdfs::create_directories(dir.path() / "buffers");
    { std::ofstream(dir.path() / "session.json") << "{ not json"; }
    { std::ofstream(dir.path() / "buffers" / "precious.txt") << "unsaved work"; }
    SessionStore store(dir.path());
    std::vector<std::string> warnings;
    CHECK_FALSE(store.load(warnings));
    CHECK(stdfs::exists(dir.path() / "buffers" / "precious.txt"));
}

TEST_CASE("session writer: background write, newest wins, flush on destruction") {
    test::TempDir dir;
    {
        SessionWriter writer(dir.path(), [] {});
        Session old = sample();
        old.folder = "/old";
        writer.submit(std::move(old));
        Session newest = sample();
        newest.folder = "/new";
        REQUIRE(writer.save_now(std::move(newest)));  // новее ожидающей: та уже не перезапишет
        writer.submit(sample());                     // дописывается деструктором
    }
    {
        SessionWriter writer(dir.path(), [] {});
        std::vector<std::string> warnings;
        auto loaded = writer.load(warnings);
        REQUIRE(loaded);
        REQUIRE(loaded->has_value());
        CHECK((*loaded)->folder == stdfs::path("/home/u/project"));
        CHECK(writer.take_error() == std::nullopt);
    }
    {
        // Каталог нельзя создать (на его месте файл) — ошибка приходит через take_error.
        const stdfs::path blocked = dir.path() / "blocked";
        { std::ofstream(blocked) << "file"; }
        int woken = 0;
        std::optional<std::string> error;
        {
            SessionWriter writer(blocked, [&] { ++woken; });
            writer.submit(sample());
            for (int i = 0; i < 200 && !error; ++i) {
                error = writer.take_error();
                if (!error) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        CHECK(error.has_value());
        CHECK(woken >= 1);
    }
}

TEST_CASE("sessions of folders: directories, the last session, legacy migration") {
    test::TempDir state;
    const stdfs::path a = state.path() / "work" / "alpha";
    const stdfs::path b = state.path() / "work" / "be ta!";
    stdfs::create_directories(a);
    stdfs::create_directories(b);
    const stdfs::path da = session_dir(state.path(), a);
    CHECK(da.parent_path() == state.path() / "sessions");
    CHECK(fs::to_utf8(da.filename()).ends_with("-alpha"));
    CHECK(session_dir(state.path(), a / "." / "") == da);  // тот же путь в другой записи
    CHECK(session_dir(state.path(), b) != da);
#ifdef _WIN32
    CHECK(session_dir(state.path(), a.parent_path() / (a.filename().string() + "\\")) == da);
#else
    CHECK(session_dir(state.path(), a.parent_path() / (a.filename().string() + "\\")) != da);
#endif
    CHECK(fs::to_utf8(session_dir(state.path(), b).filename()).ends_with("-be_ta_"));
    CHECK(session_dir(state.path(), std::nullopt).filename() == "no-folder");

    CHECK_FALSE(read_last_session(state.path()));
    REQUIRE(write_last_session(state.path(), a));
    CHECK(read_last_session(state.path()) == std::optional<std::optional<stdfs::path>>(a));
    REQUIRE(write_last_session(state.path(), std::nullopt));
    const auto none = read_last_session(state.path());
    REQUIRE(none);
    CHECK_FALSE(none->has_value());  // последней была сессия без папки
    stdfs::remove(state.path() / "last.json");

    // Прежний формат: одна сессия в корне каталога состояния — переезжает к своей папке.
    {
        SessionStore old(state.path());
        Session s = sample();
        s.folder = a;
        REQUIRE(old.save(s));
    }
    migrate_legacy_session(state.path());
    CHECK_FALSE(stdfs::exists(state.path() / "session.json"));
    CHECK_FALSE(stdfs::exists(state.path() / "buffers"));
    SessionStore moved(da);
    std::vector<std::string> warnings;
    auto loaded = moved.load(warnings);
    REQUIRE(loaded);
    REQUIRE(loaded->has_value());
    CHECK((*loaded)->folder == a);
    REQUIRE((*loaded)->buffers[0].unsaved);
    CHECK((*loaded)->buffers[0].unsaved->text.text() == "edited\n");  // несохранённое не потерялось
    CHECK(read_last_session(state.path()) == std::optional<std::optional<stdfs::path>>(a));
    migrate_legacy_session(state.path());  // повторно — ничего не делает
}

TEST_CASE("session: deletion recovery flag survives empty text and repeated saves") {
    test::TempDir dir;
    Session s = sample();
    auto& u = s.buffers[0].unsaved;
    REQUIRE(u);
    u->text = PieceTree().snapshot();
    u->disk_missing = true;
    // После восстановления отсутствующего файла mtime больше нет: нужен явный флаг.
    u->disk_mtime.reset();
    for (int n = 0; n < 2; ++n) {
        SessionWriter writer(dir.path(), [] {});
        REQUIRE(writer.save_now(s));
        std::vector<std::string> warnings;
        auto loaded = writer.load(warnings);
        REQUIRE(loaded);
        REQUIRE(*loaded);
        CHECK(warnings.empty());
        s = std::move(**loaded);
        REQUIRE(s.buffers[0].unsaved);
        CHECK(s.buffers[0].unsaved->disk_missing);
        CHECK(s.buffers[0].unsaved->text.empty());
        CHECK_FALSE(s.buffers[0].unsaved->disk_mtime);
    }
    // Старые сессии версии 1 без нового поля по-прежнему читаются.
    const auto old = json::parse(R"({"version":1,"buffers":[{"path":"/a","unsaved":{"key":"k1"}}]})");
    REQUIRE(old);
    std::vector<std::string> warnings;
    const auto back = session_from_json(*old, warnings);
    REQUIRE(back);
    REQUIRE(back->buffers.size() == 1);
    REQUIRE(back->buffers[0].unsaved);
    CHECK_FALSE(back->buffers[0].unsaved->disk_missing);
}

TEST_CASE("session: optional file revisions distinguish legacy, absent and existing baselines") {
    for (const auto& revision : {std::optional<std::string>{}, std::optional<std::string>{""},
                                 std::optional<std::string>{"posix1:1:2:3:4:5:6:7"}}) {
        Session s = sample();
        auto text = s.buffers[0].unsaved.value_or(SessionText{});
        text.disk_revision = revision;
        text.disk_digest = std::string(64, 'a');
        s.buffers[0].unsaved = std::move(text);
        std::vector<std::string> warnings;
        const auto restored = session_from_json(session_to_json(s), warnings);
        REQUIRE(restored);
        CHECK(warnings.empty());
        REQUIRE(restored->buffers[0].unsaved);
        const auto restored_text = restored->buffers[0].unsaved.value_or(SessionText{});
        CHECK(restored_text.disk_revision == revision);
        CHECK(restored_text.disk_digest == std::string(64, 'a'));
    }
    Session s = sample();
    auto text = s.buffers[0].unsaved.value_or(SessionText{});
    text.disk_revision = std::string(513, 'x');
    text.disk_digest = std::string(64, 'z');
    s.buffers[0].unsaved = std::move(text);
    std::vector<std::string> warnings;
    const auto bounded = session_from_json(session_to_json(s), warnings);
    REQUIRE(bounded);
    REQUIRE(bounded->buffers[0].unsaved);
    const auto bounded_text = bounded->buffers[0].unsaved.value_or(SessionText{});
    CHECK_FALSE(bounded_text.disk_revision);
    CHECK_FALSE(bounded_text.disk_digest);
}

TEST_CASE("session: search history roundtrips flags, replacements and paths with bounds") {
    Session session;
    session.search_history.queries.remember({"old"});
    session.search_history.queries.remember({"цель.*", true, true, true});
    session.search_history.replacements.remember(""); session.search_history.replacements.remember("$1\nновое");
    session.search_history.locations.remember("src/*.cpp");
    std::vector<std::string> warnings;
    const auto restored = session_from_json(session_to_json(session), warnings); REQUIRE(restored);
    CHECK(restored->search_history.queries.entries() == session.search_history.queries.entries());
    CHECK(restored->search_history.replacements.entries() == session.search_history.replacements.entries());
    CHECK(restored->search_history.locations.entries() == session.search_history.locations.entries());
    auto value = session_to_json(session);
    json::Object oversized; oversized.set("pattern", std::string(4097, 'x'));
    json::Object history; history.set("queries", json::Array{1, "invalid", std::move(oversized)}); history.set("replacements", json::Array{false, "good"});
    value.as_object()->set("search_history", std::move(history));
    const auto invalid = session_from_json(value, warnings); REQUIRE(invalid); CHECK(invalid->search_history.queries.entries().empty()); CHECK(invalid->search_history.replacements.entries() == std::vector<std::string>{"good"});
}
