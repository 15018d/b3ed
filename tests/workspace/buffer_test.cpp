// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif

#include <format>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "platform/content_digest.hpp"
#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "workspace/workspace.hpp"

using namespace b3ed;
using namespace std::chrono_literals;
using R = Buffer::AutoSaveResult;

namespace {
bool verified_change(const Buffer& buffer) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    for (;;) {
        const bool changed = buffer.changed_on_disk();
        if (!buffer.disk_verification()) return changed;
        if (std::chrono::steady_clock::now() >= deadline) {
            FAIL("File verification timed out");
            return true;
        }
        std::this_thread::sleep_for(1ms);
    }
}
}  // namespace

TEST_CASE("buffer: background verification accepts metadata changes but protects original bytes") {
    const test::TempDir dir;
    const auto path = dir.path() / "saved.txt";
    REQUIRE(fs::write_file_atomic(path, "original"));
    const auto verifier = std::make_shared<FileVerifier>(nullptr);
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    auto& buffer = **opened;
    buffer.set_file_verifier(verifier);
    const auto original = buffer.disk_digest();
    REQUIRE(original);
    REQUIRE(buffer.document().replace(0, 8, "local"));
    test::change_file_metadata(path, true);
    CHECK_FALSE(verified_change(buffer));
    CHECK(buffer.document().text().text() == "local");
    CHECK(buffer.disk_digest() == original);
    buffer.auto_save().configure(AutoSave::Mode::kAfterDelay, 1ms);
    test::change_file_metadata(path, false);
    CHECK(buffer.auto_save_now(Buffer::Clock::now(), false).result == R::kPostponed);
    CHECK_FALSE(buffer.auto_save().conflict());
    CHECK_FALSE(buffer.auto_save().deadline());
    CHECK_FALSE(verified_change(buffer));
    CHECK(buffer.auto_save_now(Buffer::Clock::now(), false).result == R::kSaved);
    const auto mtime = std::filesystem::last_write_time(path);
    std::ofstream(path) << "other";
    std::filesystem::last_write_time(path, mtime);
    CHECK(verified_change(buffer));
    REQUIRE(buffer.document().insert(5, "!"));
    buffer.auto_save().configure(AutoSave::Mode::kAfterDelay, 1ms);
    CHECK(buffer.auto_save_now(Buffer::Clock::now(), false).result == R::kConflict);
    CHECK(*fs::read_file(path) == "other");
    REQUIRE(buffer.save());
    CHECK_FALSE(verified_change(buffer));
    const auto expected = fs::content_digest("local!");
    REQUIRE(expected);
    CHECK(buffer.disk_digest() == std::optional<std::string>{*expected});
}

TEST_CASE(
    "buffer: saved raw digest survives format changes and recovery without trusting foreign "
    "contents") {
    const test::TempDir dir;
    const auto path = dir.path() / "utf16.txt";
    const auto doc = std::make_shared<Document>("first\nsecond\n", LineEnding::CRLF);
    doc->set_encoding(Encoding::Utf16LE, true);
    Buffer saved(doc, path);
    REQUIRE(saved.save());
    const auto raw = fs::read_file(path);
    REQUIRE(raw);
    CHECK(saved.disk_digest() == fs::content_digest(*raw).value());
    const auto verifier = std::make_shared<FileVerifier>(nullptr);
    const auto revision = saved.disk_revision();
    const auto digest = saved.disk_digest();
    auto recovered = Buffer::open(path);
    REQUIRE(recovered);
    (*recovered)->set_file_verifier(verifier);
    REQUIRE((*recovered)
                ->restore_unsaved("draft", LineEnding::LF, Encoding::Utf8, false, false, revision,
                                  digest));
    test::change_file_metadata(path, true);
    CHECK_FALSE(verified_change(**recovered));
    REQUIRE(fs::write_file_atomic(path, "foreign"));
    auto again = Buffer::open(path);
    REQUIRE(again);
    (*again)->set_file_verifier(verifier);
    REQUIRE((*again)->restore_unsaved("draft", LineEnding::LF, Encoding::Utf8, false, false,
                                      revision, digest));
    CHECK(verified_change(**again));
    auto legacy = Buffer::open(path);
    REQUIRE(legacy);
    (*legacy)->set_file_verifier(verifier);
    REQUIRE((*legacy)->restore_unsaved("draft", LineEnding::LF, Encoding::Utf8, false, false,
                                       revision));
    CHECK((*legacy)->changed_on_disk());
    CHECK_FALSE((*legacy)->disk_verification());
}

namespace {

void write(const std::filesystem::path& p, std::string_view text) {
    std::ofstream(p, std::ios::binary) << text;
}

std::string read(const std::filesystem::path& p) {
    auto t = fs::read_file(p);
    REQUIRE(t);
    return *t;
}

// «Другая программа» изменила файл: содержимое и время изменения (заведомо другое).
void touch_externally(const std::filesystem::path& p, std::string_view text) {
    const auto before = std::filesystem::last_write_time(p);
    write(p, text);
    std::filesystem::last_write_time(p, before + 2s);
}

}  // namespace

TEST_CASE("buffer: open existing and new files, names") {
    test::TempDir dir;
    write(dir.path() / "a.txt", "hello\n");
    auto a = Buffer::open(dir.path() / "a.txt");
    REQUIRE(a);
    CHECK((*a)->document().text().text() == "hello\n");
    CHECK((*a)->name() == "a.txt");
    CHECK_FALSE((*a)->changed_on_disk());

    auto n = Buffer::open(dir.path() / "new.txt");  // ещё не существует
    REQUIRE(n);
    CHECK((*n)->document().text().empty());
    CHECK_FALSE((*n)->changed_on_disk());
    (void)(*n)->document().insert(0, "x");
    REQUIRE((*n)->save());
    CHECK(read(dir.path() / "new.txt") == "x");

    // Путь хранится абсолютным и нормализованным, как бы его ни передали.
    const Buffer rel(std::make_shared<Document>(), std::filesystem::path("sub/../x.txt"));
    REQUIRE(rel.path());
    CHECK(rel.path()->is_absolute());
    CHECK(*rel.path() == (std::filesystem::current_path() / "x.txt").lexically_normal());

    const Buffer u(std::make_shared<Document>(), 1);
    CHECK(u.name() == "untitled");
    CHECK(Buffer(std::make_shared<Document>(), 3).name() == "untitled 3");
}

TEST_CASE("buffer: auto save writes, skips untitled and IME, refuses to overwrite external changes") {
    test::TempDir dir;
    const auto path = dir.path() / "f.txt";
    write(path, "one");
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    Buffer& b = **opened;
    b.auto_save().configure(AutoSave::Mode::kAfterDelay, 100ms);
    int saved_signals = 0;
    const Connection c = b.on_saved().connect([&](const std::filesystem::path&) { ++saved_signals; });

    CHECK(b.auto_save_now(Buffer::Clock::now(), false).result == R::kClean);
    (void)b.document().insert(3, " two");
    CHECK(b.auto_save().deadline());  // правка запустила таймер
    CHECK(b.auto_save_now(Buffer::Clock::now(), true).result == R::kPostponed);
    CHECK(read(path) == "one");
    CHECK(b.auto_save_now(Buffer::Clock::now(), false).result == R::kSaved);
    CHECK(read(path) == "one two");
    CHECK_FALSE(b.is_modified());
    CHECK(saved_signals == 1);

    // Другая программа переписала файл — наши правки его не затирают.
    touch_externally(path, "external");
    CHECK(b.changed_on_disk());
    (void)b.document().insert(0, "!");
    const auto outcome = b.auto_save_now(Buffer::Clock::now(), false);
    CHECK(outcome.result == R::kConflict);
    CHECK(outcome.message.find("changed on disk") != std::string::npos);
    CHECK(read(path) == "external");
    CHECK(b.auto_save().conflict());
    (void)b.document().insert(0, "?");  // новые правки конфликт не снимают
    CHECK_FALSE(b.auto_save().deadline());
    // Явное сохранение — решение пользователя.
    REQUIRE(b.save());
    CHECK(read(path) == "?!one two");
    CHECK_FALSE(b.auto_save().conflict());

    Buffer u(std::make_shared<Document>(), 1);
    u.auto_save().configure(AutoSave::Mode::kAfterDelay, 100ms);
    (void)u.document().insert(0, "x");
    CHECK_FALSE(u.auto_save().deadline());  // безымянный: таймер даже не заводится
    CHECK(u.auto_save_now(Buffer::Clock::now(), false).result == R::kSkipped);
    CHECK_FALSE(u.save());
}

TEST_CASE("buffer: failed auto save pauses until the next edit") {
    test::TempDir dir;
    const auto path = dir.path() / "missing-dir" / "f.txt";  // каталога нет — запись не удастся
    Buffer b(std::make_shared<Document>(), path);
    b.auto_save().configure(AutoSave::Mode::kAfterDelay, 100ms);
    (void)b.document().insert(0, "x");
    const auto outcome = b.auto_save_now(Buffer::Clock::now(), false);
    CHECK(outcome.result == R::kFailed);
    CHECK(outcome.message.starts_with("Auto Save failed"));
    CHECK(b.auto_save().paused());
    CHECK_FALSE(b.auto_save().deadline());
    (void)b.document().insert(1, "y");
    CHECK(b.auto_save().deadline());
}

TEST_CASE("buffer: save as gives an untitled buffer a name") {
    test::TempDir dir;
    Buffer b(std::make_shared<Document>("text"), 2);
    REQUIRE(b.save_as(dir.path() / "named.txt"));
    CHECK(b.name() == "named.txt");
    CHECK(b.untitled_number() == 0);
    CHECK(read(dir.path() / "named.txt") == "text");
}

TEST_CASE("workspace: no duplicates, untitled numbering, reopen closed") {
    test::TempDir dir;
    write(dir.path() / "a.txt", "a");
    Workspace ws;
    auto first = ws.open(dir.path() / "a.txt");
    REQUIRE(first);
    CHECK(first->opened);
    auto again = ws.open(dir.path() / "." / "a.txt");  // другой путь к тому же файлу
    REQUIRE(again);
    CHECK_FALSE(again->opened);
    CHECK(again->buffer == first->buffer);
    auto fresh = ws.open(dir.path() / "sub" / ".." / "new.txt");  // ещё не существует
    REQUIRE(fresh);
    CHECK(ws.find(dir.path() / "new.txt") == fresh->buffer);

    Buffer& u1 = ws.new_untitled();
    Buffer& u2 = ws.new_untitled("hello");
    CHECK(u1.name() == "untitled");
    CHECK(u2.name() == "untitled 2");
    CHECK(u2.document().text().text() == "hello");
    ws.close(u1);
    CHECK(ws.new_untitled().name() == "untitled");  // свободный номер переиспользуется
    CHECK(ws.find(u2.id()) == &u2);

    CHECK(ws.buffers().size() == 4);
    CHECK_FALSE(ws.pop_closed());  // безымянные не запоминаются
    ws.close(*first->buffer);
    ws.close(*fresh->buffer);
    auto last = ws.pop_closed();
    REQUIRE(last);
    CHECK(same_file(*last, dir.path() / "new.txt"));
    REQUIRE(ws.open(dir.path() / "a.txt"));
    CHECK_FALSE(ws.pop_closed());  // a.txt снова открыт — пропускается
}

TEST_CASE("workspace: auto save settings apply to existing and new buffers") {
    test::TempDir dir;
    Workspace ws;
    auto a = ws.open(dir.path() / "a.txt");
    REQUIRE(a);
    ws.configure_auto_save(AutoSave::Mode::kAfterDelay, 200ms);
    auto b = ws.open(dir.path() / "b.txt");
    REQUIRE(b);
    CHECK(b->buffer->auto_save().mode() == AutoSave::Mode::kAfterDelay);
    CHECK_FALSE(ws.next_auto_save());
    (void)a->buffer->document().insert(0, "x");
    (void)b->buffer->document().insert(0, "y");
    REQUIRE(ws.next_auto_save());
    CHECK(ws.next_auto_save() == a->buffer->auto_save().deadline());  // a правили раньше
    CHECK(ws.modified_count() == 2);
}

TEST_CASE("buffer: reload from disk is one undoable edit of the changed middle") {
    test::TempDir dir;
    const auto path = dir.path() / "r.txt";
    write(path, "alpha\nбета\ngamma\n");
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    Buffer& b = **opened;
    std::vector<std::pair<std::size_t, std::size_t>> edits;  // (offset, удалено)
    const Connection c = b.document().on_change().connect([&](const DocumentChange& ch) {
        for (const TextChange& t : ch.changes) edits.emplace_back(t.offset, t.old_length);
    });
    touch_externally(path, "alpha\nбуква\ngamma\n");
    CHECK(b.changed_on_disk());
    REQUIRE(b.reload());
    CHECK(b.document().text().text() == "alpha\nбуква\ngamma\n");
    CHECK_FALSE(b.is_modified());
    CHECK_FALSE(b.changed_on_disk());
    REQUIRE(edits.size() == 1);
    CHECK(edits[0].first >= 6);  // «alpha\n» и общий префикс «б» не тронуты
    CHECK(edits[0].first <= 8);
    REQUIRE(b.document().undo());  // Ctrl+Z возвращает текст до перезагрузки
    CHECK(b.document().text().text() == "alpha\nбета\ngamma\n");

    std::filesystem::remove(path);
    CHECK(b.deleted_on_disk());
    CHECK_FALSE(b.reload());
    CHECK(b.document().text().text() == "alpha\nбета\ngamma\n");
}

TEST_CASE("buffer: restored unsaved changes are one edit over the file on disk") {
    test::TempDir dir;
    const auto path = dir.path() / "r.txt";
    write(path, "disk\n");
    auto b = Buffer::open(path);
    REQUIRE(b);
    Buffer& buf = **b;
    REQUIRE(buf.restore_unsaved("disk + mine\n", LineEnding::CRLF, Encoding::Utf8, true));
    CHECK(buf.is_modified());
    CHECK(buf.document().text().text() == "disk + mine\n");
    CHECK(buf.document().line_ending() == LineEnding::CRLF);
    CHECK(buf.document().has_bom());
    CHECK(buf.disk_mtime() == fs::modification_time(path));
    // Отмена возвращает версию с диска одним шагом.
    REQUIRE(buf.document().undo());
    CHECK(buf.document().text().text() == "disk\n");
    CHECK_FALSE(buf.document().can_undo());

    // Безымянный: восстановленный текст — несохранённый.
    Workspace ws;
    Buffer& u = ws.new_untitled();
    REQUIRE(u.restore_unsaved("draft", LineEnding::LF, Encoding::Utf8, false));
    CHECK(u.is_modified());
    CHECK(u.document().text().text() == "draft");

    // Недавно закрытые восстанавливаются, лишние отбрасываются (самые старые).
    std::vector<std::filesystem::path> closed;
    for (std::size_t i = 0; i < Workspace::kMaxClosed + 5; ++i) closed.emplace_back(std::format("/f{}", i));
    ws.set_closed(closed);
    CHECK(ws.closed().size() == Workspace::kMaxClosed);
    CHECK(ws.closed().back() == closed.back());
}

TEST_CASE("buffer: external deletion preserves clean text and pauses auto save") {
    test::TempDir dir;
    const auto path = dir.path() / "deleted.txt";
    write(path, "original");
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    Buffer& b = **opened;
    b.auto_save().configure(AutoSave::Mode::kAfterDelay, 100ms);
    const auto state = b.document().history().current_state();
    REQUIRE(std::filesystem::remove(path));
    REQUIRE(b.check_disk_deletion());
    CHECK(b.disk_missing());
    CHECK(b.is_modified());
    CHECK_FALSE(b.document().is_modified());
    CHECK(b.document().history().current_state() == state);
    CHECK(b.document().text().text() == "original");
    CHECK(b.changed_on_disk());
    CHECK(b.auto_save().conflict());
    CHECK_FALSE(b.auto_save().deadline());
    CHECK(b.auto_save_now(Buffer::Clock::now(), false).result == R::kConflict);
    CHECK_FALSE(std::filesystem::exists(path));
    REQUIRE(b.document().insert(8, "!"));
    REQUIRE(b.document().undo());
    CHECK(b.is_modified());  // отмена набора не восстанавливает удалённый файл
    CHECK_FALSE(b.auto_save().deadline());
    REQUIRE(b.save());
    CHECK(read(path) == "original");
    CHECK_FALSE(b.disk_missing());
    CHECK_FALSE(b.is_modified());
    CHECK_FALSE(b.changed_on_disk());
    CHECK_FALSE(b.auto_save().conflict());
}

TEST_CASE("buffer: auto save notices deletion before a watcher notification") {
    test::TempDir dir;
    const auto path = dir.path() / "empty.txt";
    write(path, "");
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    Buffer& b = **opened;
    REQUIRE(std::filesystem::remove(path));
    CHECK(b.auto_save_now(Buffer::Clock::now(), false).result == R::kConflict);
    CHECK(b.is_modified());
    CHECK(b.disk_missing());
    CHECK_FALSE(b.document().can_undo());
    REQUIRE(b.save());
    CHECK(read(path).empty());
    CHECK_FALSE(b.is_modified());
}

TEST_CASE("buffer: restored empty deleted files remain unsaved across captures") {
    test::TempDir dir;
    const auto path = dir.path() / "empty.txt";
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    Buffer& b = **opened;
    REQUIRE(b.restore_unsaved("", LineEnding::LF, Encoding::Utf8, false, true));
    CHECK(b.is_modified());
    CHECK(b.disk_missing());
    CHECK_FALSE(b.document().is_modified());
    CHECK(b.deleted_on_disk());
    CHECK(b.changed_on_disk());
    b.auto_save().configure(AutoSave::Mode::kAfterDelay, 100ms);
    CHECK(b.auto_save().conflict());
    CHECK_FALSE(b.auto_save().deadline());
    CHECK(b.auto_save_now(Buffer::Clock::now(), false).result == R::kConflict);
    CHECK_FALSE(std::filesystem::exists(path));
    const auto other = dir.path() / "saved-as.txt";
    REQUIRE(b.save_as(other));
    CHECK(read(other).empty());
    CHECK_FALSE(b.disk_missing());
    CHECK_FALSE(b.is_modified());
    CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("buffer: reappearing files retain the recovery snapshot until explicit resolution") {
    test::TempDir dir;
    const auto path = dir.path() / "reappeared.txt";
    write(path, "original");
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    Buffer& b = **opened;
    REQUIRE(std::filesystem::remove(path));
    REQUIRE(b.check_disk_deletion());
    CHECK_FALSE(b.reload());
    CHECK(b.disk_missing());
    write(path, "external");
    CHECK_FALSE(b.deleted_on_disk());
    CHECK_FALSE(b.check_disk_deletion());
    CHECK(b.disk_missing());
    CHECK(b.is_modified());
    CHECK(b.auto_save_now(Buffer::Clock::now(), false).result == R::kConflict);
    CHECK(read(path) == "external");
    REQUIRE(b.reload());
    CHECK_FALSE(b.disk_missing());
    CHECK_FALSE(b.is_modified());
    CHECK_FALSE(b.auto_save().conflict());
    CHECK(b.document().text().text() == "external");
    REQUIRE(b.document().undo());
    CHECK(b.document().text().text() == "original");
    CHECK(b.is_modified());
}

TEST_CASE("buffer: new named files and untitled documents are not externally deleted") {
    test::TempDir dir;
    auto opened = Buffer::open(dir.path() / "new.txt");
    REQUIRE(opened);
    Buffer& b = **opened;
    CHECK_FALSE(b.check_disk_deletion());
    CHECK_FALSE(b.disk_missing());
    CHECK_FALSE(b.is_modified());
    REQUIRE(b.restore_unsaved("new", LineEnding::LF, Encoding::Utf8, false));
    CHECK(b.auto_save_now(Buffer::Clock::now(), false).result == R::kSaved);
    CHECK(read(*b.path()) == "new");
    Buffer untitled(std::make_shared<Document>(), 1);
    REQUIRE(untitled.restore_unsaved("", LineEnding::LF, Encoding::Utf8, false, true));
    CHECK_FALSE(untitled.check_disk_deletion());
    CHECK_FALSE(untitled.disk_missing());
    CHECK_FALSE(untitled.is_modified());
}

TEST_CASE("buffer: a filesystem error is not reported as external deletion") {
    test::TempDir dir;
    const auto path = dir.path() / "loop.txt";
    write(path, "original");
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    Buffer& b = **opened;
    REQUIRE(std::filesystem::remove(path));
    if (!test::create_test_symlink(path.filename(), path)) {
        MESSAGE("Symlink creation is unavailable in this environment");
        return;
    }
    CHECK_FALSE(b.deleted_on_disk());
    CHECK_FALSE(b.check_disk_deletion());
    CHECK_FALSE(b.disk_missing());
    CHECK(b.document().text().text() == "original");
}

TEST_CASE("buffer: replacements with preserved mtime are external changes") {
    test::TempDir dir;
    const auto path = dir.path() / "preserved.txt";
    write(path, "original");
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    Buffer& b = **opened;
    const auto mtime = std::filesystem::last_write_time(path);
    REQUIRE(fs::write_file_atomic(path, "external"));
    std::filesystem::last_write_time(path, mtime);
    CHECK(b.changed_on_disk());
    REQUIRE(b.document().insert(8, "!"));
    CHECK(b.auto_save_now(Buffer::Clock::now(), false).result == R::kConflict);
    CHECK(read(path) == "external");
}

TEST_CASE("buffer: reload and explicit save establish a new disk revision") {
    test::TempDir dir;
    const auto path = dir.path() / "revision.txt";
    write(path, "original");
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    Buffer& b = **opened;
    const auto mtime = std::filesystem::last_write_time(path);
    REQUIRE(fs::write_file_atomic(path, "external"));
    std::filesystem::last_write_time(path, mtime);
    CHECK(b.changed_on_disk());
    REQUIRE(b.reload());
    CHECK(b.document().text().text() == "external");
    CHECK_FALSE(b.changed_on_disk());
    REQUIRE(b.document().insert(8, "!"));
    REQUIRE(b.save());
    CHECK_FALSE(b.changed_on_disk());
    // Переименование редактором обновляет метаданные, но не создаёт конфликт.
    const auto renamed = dir.path() / "renamed.txt";
    REQUIRE(fs::rename_no_replace(path, renamed));
    b.set_path(renamed);
    CHECK_FALSE(b.changed_on_disk());
}

TEST_CASE("buffer: recovery retains the original disk revision across repeated restarts") {
    test::TempDir dir;
    const auto path = dir.path() / "revision.txt";
    write(path, "original");
    auto opened = Buffer::open(path);
    REQUIRE(opened);
    auto revision = (*opened)->disk_revision();
    REQUIRE(revision);
    const auto mtime = std::filesystem::last_write_time(path);
    REQUIRE(fs::write_file_atomic(path, "external"));
    std::filesystem::last_write_time(path, mtime);
    for (int restart = 0; restart < 2; ++restart) {
        auto restored = Buffer::open(path);
        REQUIRE(restored);
        Buffer& b = **restored;
        REQUIRE(b.restore_unsaved("original!", LineEnding::LF, Encoding::Utf8, false, false, revision));
        CHECK(b.changed_on_disk());
        CHECK(b.auto_save_now(Buffer::Clock::now(), false).result == R::kConflict);
        CHECK(read(path) == "external");
        revision = b.disk_revision();
    }
    // Известное отсутствие файла тоже сохраняется как исходная версия.
    auto created = Buffer::open(path);
    REQUIRE(created);
    REQUIRE((*created)->restore_unsaved("draft", LineEnding::LF, Encoding::Utf8, false, false, std::string{}));
    CHECK((*created)->changed_on_disk());
    CHECK_FALSE((*created)->disk_revision());
}

TEST_CASE("buffer: opening a symlink loop returns an error instead of an empty new file") {
    test::TempDir dir;
    const auto path = dir.path() / "loop.txt";
    if (!test::create_test_symlink(path.filename(), path)) {
        MESSAGE("Symlink creation is unavailable in this environment");
        return;
    }
    CHECK_FALSE(Buffer::open(path));
}

TEST_CASE("workspace: failed path resolution never aliases unrelated buffers") {
    const test::TempDir dir;
    const auto first = dir.path() / "first";
    const auto second = dir.path() / "second";
    REQUIRE(fs::write_file_atomic(first, "keep this document"));
    Workspace workspace;
    const auto opened = workspace.open(first);
    REQUIRE(opened);
    std::filesystem::remove(first);
    if (!test::create_test_symlink(first.filename(), first)) {
        MESSAGE("Symlink creation is unavailable in this environment");
        return;
    }
    if (!test::create_test_symlink(second.filename(), second)) {
        MESSAGE("Symlink creation is unavailable in this environment");
        return;
    }
    CHECK_FALSE(same_file(first, second));
    CHECK(workspace.find(first) == opened->buffer);
    CHECK(workspace.find(second) == nullptr);
    CHECK_FALSE(workspace.open(second));
    CHECK(workspace.buffers().size() == 1);
    CHECK(opened->buffer->document().text().text() == "keep this document");
}

#ifndef _WIN32
TEST_CASE("buffer: failed save-as to a FIFO preserves dirty state and the untitled path") {
    const test::TempDir dir;
    const auto path = dir.path() / "pipe";
    REQUIRE(::mkfifo(path.c_str(), 0600) == 0);
    Buffer buffer(std::make_shared<Document>(), 1);
    REQUIRE(buffer.document().insert(0, "unsaved changes"));
    CHECK_FALSE(buffer.save_as(path));
    CHECK_FALSE(buffer.path());
    CHECK(buffer.is_modified());
    CHECK(buffer.document().text().text() == "unsaved changes");
    struct stat info {};
    REQUIRE(::lstat(path.c_str(), &info) == 0);
    CHECK(S_ISFIFO(info.st_mode));
}
#endif

TEST_CASE("workspace: exact path lookup preserves hard-link, symlink and new-file aliases") {
    const test::TempDir dir;
    const auto path = dir.path() / "first";
    const auto hard = dir.path() / "hard";
    const auto link = dir.path() / "link";
    REQUIRE(fs::write_file_atomic(path, "source"));
    std::filesystem::create_hard_link(path, hard);
    if (!test::create_test_symlink(path.filename(), link)) {
        MESSAGE("Symlink creation is unavailable in this environment");
        return;
    }
    Workspace workspace;
    const auto first = workspace.open(path);
    REQUIRE(first);
    for (const auto& alias : {path, hard, link}) {
        const auto opened = workspace.open(alias);
        REQUIRE(opened);
        CHECK_FALSE(opened->opened);
        CHECK(opened->buffer == first->buffer);
    }
    const auto fresh = dir.path() / "new";
    const auto opened = workspace.open(fresh);
    REQUIRE(opened);
    CHECK(same_file(fresh, dir.path() / "sub" / ".." / "new"));
    CHECK(workspace.find(dir.path() / "." / "new") == opened->buffer);
    CHECK(workspace.buffers().size() == 2);
}
