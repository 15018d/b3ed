// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <chrono>
#include <string>
#include <vector>

#include "core/document.hpp"

using namespace b3ed;
using namespace std::chrono_literals;
using namespace std::string_literals;

namespace {

constexpr UndoGroup kTyping = 1;
constexpr UndoGroup kDeleting = 2;

// Фиксированное «время», чтобы тесты группировки не зависели от часов.
History::Clock::time_point at(std::chrono::milliseconds ms) {
    return History::Clock::time_point{} + ms;
}

std::string serialize(const Document& doc, bool allow_lossy = false, Status* status = nullptr) {
    std::string out;
    Status st = doc.serialize(
        [&](std::string_view chunk) {
            out.append(chunk);
            return Status{};
        },
        allow_lossy);
    if (status) *status = st;
    return out;
}

struct Recorder {
    struct Event {
        ChangeCause cause;
        std::vector<TextChange> changes;
        std::string before, after;
        std::uint64_t version;
    };
    std::vector<Event> events;
    Connection conn;

    explicit Recorder(Document& doc) {
        conn = doc.on_change().connect([this](const DocumentChange& c) {
            events.push_back({c.cause, {c.changes.begin(), c.changes.end()}, c.before.text(),
                              c.after.text(), c.version});
        });
    }
};

}  // namespace

TEST_CASE("document: basic edits and notifications") {
    Document doc("hello world", LineEnding::LF);
    Recorder rec(doc);

    REQUIRE(doc.insert(5, ","));
    CHECK(doc.text().text() == "hello, world");
    REQUIRE(doc.replace(7, 5, "there"));
    CHECK(doc.text().text() == "hello, there");
    REQUIRE(doc.erase(0, 7));
    CHECK(doc.text().text() == "there");
    CHECK(doc.version() == 3);

    REQUIRE(rec.events.size() == 3);
    CHECK(rec.events[0].cause == ChangeCause::Edit);
    CHECK(rec.events[0].changes == std::vector<TextChange>{{5, 0, 1}});
    CHECK(rec.events[0].before == "hello world");
    CHECK(rec.events[0].after == "hello, world");
    CHECK(rec.events[1].changes == std::vector<TextChange>{{7, 5, 5}});
    CHECK(rec.events[2].version == 3);

    // Пустая правка ничего не меняет и не порождает событий.
    REQUIRE(doc.insert(2, ""));
    CHECK(doc.version() == 3);
    CHECK(rec.events.size() == 3);
}

TEST_CASE("document: batch edits (multi-cursor style)") {
    Document doc("a b c", LineEnding::LF);
    Recorder rec(doc);
    const TextEdit edits[] = {{0, 1, "X"}, {2, 1, "YY"}, {4, 1, ""}, {5, 0, "!"}};
    REQUIRE(doc.apply(edits));
    CHECK(doc.text().text() == "X YY !");
    CHECK(doc.version() == 1);
    REQUIRE(rec.events.size() == 1);
    // В порядке применения — с конца, каждое в координатах после предыдущих.
    CHECK(rec.events[0].changes ==
          std::vector<TextChange>{{5, 0, 1}, {4, 1, 0}, {2, 1, 2}, {0, 1, 1}});

    REQUIRE(doc.undo());
    CHECK(doc.text().text() == "a b c");  // весь пакет — один шаг undo

    SUBCASE("inserts at the same point keep their order") {
        const TextEdit same[] = {{1, 0, "1"}, {1, 0, "2"}, {1, 0, "3"}};
        REQUIRE(doc.apply(same));
        CHECK(doc.text().text() == "a123 b c");
    }
}

TEST_CASE("document: invalid batches are rejected atomically") {
    Document doc("0123456789", LineEnding::LF);
    const TextEdit overlap[] = {{0, 5, "x"}, {4, 1, "y"}};
    CHECK_FALSE(doc.apply(overlap));
    const TextEdit unordered[] = {{5, 0, "x"}, {1, 0, "y"}};
    CHECK_FALSE(doc.apply(unordered));
    const TextEdit oob[] = {{0, 0, "ok"}, {9, 2, "x"}};
    CHECK_FALSE(doc.apply(oob));
    CHECK_FALSE(doc.insert(11, "x"));
    CHECK_FALSE(doc.erase(static_cast<std::size_t>(-1), 1));
    const TextEdit huge_len[] = {{5, static_cast<std::size_t>(-1), ""}};  // без переполнения
    CHECK_FALSE(doc.apply(huge_len));

    CHECK(doc.text().text() == "0123456789");
    CHECK(doc.version() == 0);
    CHECK_FALSE(doc.can_undo());
}

TEST_CASE("document: inserted line endings are normalized") {
    Document doc("", LineEnding::CRLF);
    REQUIRE(doc.insert(0, "a\r\nb\rc\n"));
    CHECK(doc.text().text() == "a\nb\nc\n");
    CHECK(doc.text().line_count() == 4);
    CHECK(serialize(doc) == "a\r\nb\r\nc\r\n");
}

TEST_CASE("document: undo/redo restores text and reports inverse changes") {
    Document doc("abc", LineEnding::LF);
    REQUIRE(doc.replace(1, 1, "XYZ"));
    REQUIRE(doc.insert(0, ">"));
    Recorder rec(doc);

    REQUIRE(doc.undo());
    CHECK(doc.text().text() == "aXYZc");
    REQUIRE(doc.undo());
    CHECK(doc.text().text() == "abc");
    CHECK_FALSE(doc.undo());
    CHECK(doc.can_redo());

    REQUIRE(doc.redo());
    CHECK(doc.text().text() == "aXYZc");
    REQUIRE(doc.redo());
    CHECK(doc.text().text() == ">aXYZc");
    CHECK_FALSE(doc.redo());

    REQUIRE(rec.events.size() == 4);
    CHECK(rec.events[0].cause == ChangeCause::Undo);
    CHECK(rec.events[0].changes == std::vector<TextChange>{{0, 1, 0}});
    CHECK(rec.events[1].changes == std::vector<TextChange>{{1, 3, 1}});
    CHECK(rec.events[2].cause == ChangeCause::Redo);
    CHECK(rec.events[2].changes == std::vector<TextChange>{{1, 1, 3}});
    // версия растёт монотонно и при undo — это требование LSP
    CHECK(rec.events[3].version == 6);

    SUBCASE("new edit after undo drops the redo branch") {
        REQUIRE(doc.undo());
        REQUIRE(doc.insert(0, "#"));
        CHECK_FALSE(doc.can_redo());
        CHECK(doc.text().text() == "#aXYZc");
    }
}

TEST_CASE("document: undo grouping") {
    Document doc("", LineEnding::LF);
    const auto type = [&](std::size_t off, std::string_view s, auto t) {
        REQUIRE(doc.insert(off, s, {.group = kTyping, .time = at(t)}));
    };

    SUBCASE("typing within the timeout merges") {
        type(0, "h", 0ms);
        type(1, "i", 300ms);
        type(2, "!", 900ms);
        CHECK(doc.history().undo_size() == 1);
        REQUIRE(doc.undo());
        CHECK(doc.text().empty());
    }
    SUBCASE("a pause starts a new step") {
        type(0, "a", 0ms);
        type(1, "b", 2s);
        REQUIRE(doc.undo());
        CHECK(doc.text().text() == "a");
    }
    SUBCASE("different groups do not merge") {
        type(0, "abc", 0ms);
        REQUIRE(doc.erase(2, 1, {.group = kDeleting, .time = at(10ms)}));
        REQUIRE(doc.undo());
        CHECK(doc.text().text() == "abc");
    }
    SUBCASE("kNoUndoGroup never merges") {
        REQUIRE(doc.insert(0, "a", {.group = kNoUndoGroup, .time = at(0ms)}));
        REQUIRE(doc.insert(1, "b", {.group = kNoUndoGroup, .time = at(1ms)}));
        CHECK(doc.history().undo_size() == 2);
    }
    SUBCASE("seal breaks the group") {
        type(0, "a", 0ms);
        doc.seal_undo_group();  // например, курсор переместился
        type(1, "b", 10ms);
        REQUIRE(doc.undo());
        CHECK(doc.text().text() == "a");
    }
    SUBCASE("typing after undo does not merge into the previous step") {
        type(0, "one", 0ms);
        REQUIRE(doc.insert(3, " two", {.group = kNoUndoGroup, .time = at(10ms)}));
        REQUIRE(doc.undo());  // текст "one", вершина — запись набора
        type(3, "!", 20ms);   // тот же ключ, таймаут не истёк
        REQUIRE(doc.undo());
        CHECK(doc.text().text() == "one");  // откатился только "!"
    }
}

TEST_CASE("document: modified state") {
    Document doc("abc", LineEnding::LF);
    CHECK_FALSE(doc.is_modified());

    REQUIRE(doc.insert(3, "d"));
    CHECK(doc.is_modified());
    REQUIRE(doc.undo());
    CHECK_FALSE(doc.is_modified());  // вернулись к исходному тексту
    REQUIRE(doc.redo());
    CHECK(doc.is_modified());

    doc.mark_saved();
    CHECK_FALSE(doc.is_modified());
    REQUIRE(doc.undo());
    CHECK(doc.is_modified());  // теперь «исходное» — сохранённое
    REQUIRE(doc.redo());
    CHECK_FALSE(doc.is_modified());

    SUBCASE("merged typing after save makes it modified") {
        REQUIRE(doc.insert(4, "e", {.group = kTyping, .time = at(0ms)}));
        doc.mark_saved();
        REQUIRE(doc.insert(5, "f", {.group = kTyping, .time = at(1ms)}));  // склеилось с сохранённой записью
        CHECK(doc.is_modified());
        REQUIRE(doc.undo());
        CHECK(doc.is_modified());  // откатили и "e" тоже — это не сохранённое состояние
    }
    SUBCASE("format changes count, reverting them clears") {
        doc.set_line_ending(LineEnding::CRLF);
        CHECK(doc.is_modified());
        doc.set_line_ending(LineEnding::LF);
        CHECK_FALSE(doc.is_modified());
        doc.set_encoding(Encoding::Utf8, true);
        CHECK(doc.is_modified());
    }
}

TEST_CASE("document: from_bytes detects format and serialize restores it") {
    struct Case {
        std::string bytes;
        Encoding enc;
        bool bom;
        LineEnding eol;
        std::string text;
    };
    const Case cases[] = {
        {"line1\nline2\n", Encoding::Utf8, false, LineEnding::LF, "line1\nline2\n"},
        {"\xEF\xBB\xBFline1\r\nline2", Encoding::Utf8, true, LineEnding::CRLF, "line1\nline2"},
        {"a\rb\r", Encoding::Utf8, false, LineEnding::CR, "a\nb\n"},
        {"\xFF\xFE" "a\0\r\0\n\0\x2F\x04"s, Encoding::Utf16LE, true, LineEnding::CRLF, "a\n\xD0\xAF"},
        {"\xFE\xFF\0a\0\n"s, Encoding::Utf16BE, true, LineEnding::LF, "a\n"},
        {"", Encoding::Utf8, false, LineEnding::LF, ""},
    };
    for (const Case& c : cases) {
        CAPTURE(c.text);
        LoadInfo info;
        Document doc = Document::from_bytes(std::string(c.bytes), &info, LineEnding::LF);
        CHECK(doc.text().text() == c.text);
        CHECK(doc.encoding() == c.enc);
        CHECK(doc.has_bom() == c.bom);
        CHECK(doc.line_ending() == c.eol);
        CHECK_FALSE(doc.is_modified());
        CHECK_FALSE(info.lossy);
        CHECK(serialize(doc) == c.bytes);  // байт в байт
    }
}

TEST_CASE("document: no silent data loss") {
    SUBCASE("invalid UTF-8 survives a roundtrip byte for byte") {
        const std::string bytes = "ok \xFF\xFE bad\n";
        LoadInfo info;
        Document doc = Document::from_bytes(std::string(bytes), &info);
        CHECK(info.invalid_utf8);
        CHECK(serialize(doc) == bytes);
    }
    SUBCASE("binary files are not line-normalized") {
        const std::string bytes = "\x7F" "ELF\0\r\n\r\x01"s;
        LoadInfo info;
        Document doc = Document::from_bytes(std::string(bytes), &info);
        CHECK(info.binary);
        CHECK(serialize(doc) == bytes);
    }
    SUBCASE("mixed line endings are reported") {
        LoadInfo info;
        Document doc = Document::from_bytes("a\r\nb\r\nc\n", &info, LineEnding::LF);
        CHECK(info.line_endings.mixed());
        CHECK(doc.line_ending() == LineEnding::CRLF);
        CHECK(serialize(doc) == "a\r\nb\r\nc\r\n");
    }
    SUBCASE("lossy UTF-16 decode is reported") {
        LoadInfo info;
        Document::from_bytes("\xFF\xFE\x00\xD8"s, &info);  // непарный суррогат
        CHECK(info.lossy);
    }
    SUBCASE("saving invalid UTF-8 as UTF-16 fails unless explicitly allowed") {
        Document doc = Document::from_bytes("x\xFFy");
        doc.set_encoding(Encoding::Utf16LE, true);
        Status st;
        serialize(doc, false, &st);
        CHECK_FALSE(st);
        CHECK(serialize(doc, true, &st) == "\xFF\xFEx\0\xFD\xFFy\0"s);
        CHECK(st);
    }
}

TEST_CASE("document: serialize streams large text and propagates sink errors") {
    std::string big;
    for (int i = 0; i < 20000; ++i) big += "строка " + std::to_string(i) + "\n";
    Document doc(big, LineEnding::LF);
    doc.set_line_ending(LineEnding::CRLF);
    doc.set_encoding(Encoding::Utf16BE, false);

    std::size_t chunks = 0;
    std::string out;
    REQUIRE(doc.serialize([&](std::string_view c) {
        ++chunks;
        out.append(c);
        return Status{};
    }));
    CHECK(chunks > 1);
    const Document back = Document::from_bytes("\xFE\xFF" + out, nullptr);
    CHECK(back.text().text() == big);
    CHECK(back.line_ending() == LineEnding::CRLF);

    int calls = 0;
    const Status st = doc.serialize([&](std::string_view) {
        return ++calls == 3 ? Status(Error{28, "disk full"}) : Status{};
    });
    REQUIRE_FALSE(st);
    CHECK(st.error().message == "disk full");
    CHECK(calls == 3);  // остановились на первой ошибке
}

TEST_CASE("document: UTF-8 LF serialization preserves fragmented raw bytes and sink errors") {
    std::string bytes(8191, 'x');
    bytes += "é🙂\n";
    bytes.append("\0\xFF\r", 3);
    Document doc = Document::from_bytes(std::move(bytes));
    REQUIRE(doc.insert(5, "inserted"));
    const std::string expected = doc.text().text();
    CHECK(serialize(doc) == expected);
    doc.set_encoding(Encoding::Utf8, true);
    CHECK(serialize(doc) == "\xEF\xBB\xBF" + expected);
    doc.set_encoding(Encoding::Utf8, false);
    std::size_t accepted = 0;
    int calls = 0;
    const auto status = doc.serialize([&](std::string_view chunk) -> Status {
        if (++calls == 2) return Error{28, "disk full"};
        accepted += chunk.size();
        return {};
    });
    REQUIRE_FALSE(status);
    CHECK(status.error().code == 28);
    CHECK(calls == 2);
    CHECK(accepted < expected.size());
}

TEST_CASE("document: read-only rejects edits, undo and redo") {
    Document doc("abc", LineEnding::LF);
    REQUIRE(doc.insert(3, "d"));
    doc.set_read_only(true);
    CHECK_FALSE(doc.insert(0, "x"));
    CHECK_FALSE(doc.erase(0, 1));
    CHECK_FALSE(doc.undo());
    CHECK(doc.text().text() == "abcd");
    doc.set_read_only(false);
    CHECK(doc.undo());
    CHECK(doc.text().text() == "abc");
}
