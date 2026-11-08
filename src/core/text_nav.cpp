// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/text_nav.hpp"

#include <algorithm>
#include <string>

#include "core/utf8.hpp"

namespace b3ed {

CharClass classify(char32_t cp) noexcept {
    if (cp == U'\n') return CharClass::Newline;
    if (cp < 0x80) {
        if (cp == U' ' || cp == U'\t' || cp == U'\r' || cp == U'\v' || cp == U'\f')
            return CharClass::Whitespace;
        const bool alnum = (cp >= U'0' && cp <= U'9') || (cp >= U'a' && cp <= U'z') ||
                           (cp >= U'A' && cp <= U'Z');
        return alnum || cp == U'_' ? CharClass::Word : CharClass::Punctuation;
    }
    // Пробелы Unicode (Zs) — основные.
    if (cp == 0x00A0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F ||
        cp == 0x205F || cp == 0x3000 || cp == 0xFEFF)
        return CharClass::Whitespace;
    // Знаки: Latin-1 (кроме букв), General Punctuation, Supplemental Punctuation,
    // CJK Symbols and Punctuation, полноширинные знаки ASCII.
    if ((cp >= 0x00A1 && cp <= 0x00BF && cp != 0x00AA && cp != 0x00B2 && cp != 0x00B3 &&
         cp != 0x00B5 && cp != 0x00B9 && cp != 0x00BA && cp != 0x00BC && cp != 0x00BD &&
         cp != 0x00BE) ||
        cp == 0x00D7 || cp == 0x00F7 || (cp >= 0x2010 && cp <= 0x205E) ||
        (cp >= 0x2E00 && cp <= 0x2E7F) || (cp >= 0x3001 && cp <= 0x3003) ||
        (cp >= 0x3008 && cp <= 0x3011) || (cp >= 0xFF01 && cp <= 0xFF0F) ||
        (cp >= 0xFF1A && cp <= 0xFF20))
        return CharClass::Punctuation;
    return CharClass::Word;  // буквы любых алфавитов, иероглифы, эмодзи
}

namespace {

// Последовательное чтение текста вокруг позиции: кеширует текущий кусок PieceTree,
// поэтому шаги по соседним символам не спускаются по дереву заново. Навигация по
// словам на 100 тыс. курсоров без этого тонула в O(log n) на каждый байт.
class TextReader {
public:
    explicit TextReader(const TextSnapshot& text) : text_(&text) {}

    std::size_t size() const noexcept { return text_->size(); }

    unsigned char byte(std::size_t pos) {
        if (pos < chunk_.start || pos >= chunk_.start + chunk_.data.size()) chunk_ = text_->chunk_at(pos);
        return static_cast<unsigned char>(chunk_.data[pos - chunk_.start]);
    }

    CodePointAt code_point(std::size_t pos) {
        if (pos >= size()) return {};
        const unsigned char b0 = byte(pos);
        if (b0 < 0x80) return {b0, 1};
        char buf[4];
        const std::size_t n = std::min<std::size_t>(4, size() - pos);
        for (std::size_t i = 0; i < n; ++i) buf[i] = static_cast<char>(byte(pos + i));
        const utf8::Decoded d = utf8::decode(std::string_view(buf, n), 0);
        return {d.cp, d.len};
    }

    std::size_t next(std::size_t pos) { return pos >= size() ? size() : pos + code_point(pos).len; }

    std::size_t prev(std::size_t pos) {
        pos = std::min(pos, size());
        if (pos == 0) return 0;
        // Отступаем через байты продолжения (не больше 3) и проверяем, что там
        // начинается валидная последовательность, заканчивающаяся ровно в pos.
        std::size_t p = pos - 1;
        for (int k = 0; k < 3 && p > 0 && utf8::is_continuation(byte(p)); ++k) --p;
        return p + code_point(p).len == pos ? p : pos - 1;
    }

    CharClass class_at(std::size_t pos) { return classify(code_point(pos).cp); }
    CharClass class_before(std::size_t pos) { return class_at(prev(pos)); }

private:
    const TextSnapshot* text_;
    TextSnapshot::Chunk chunk_;
};

}  // namespace

CodePointAt code_point_at(const TextSnapshot& text, std::size_t pos) {
    return TextReader(text).code_point(pos);
}

std::size_t next_char(const TextSnapshot& text, std::size_t pos) { return TextReader(text).next(pos); }

std::size_t prev_char(const TextSnapshot& text, std::size_t pos) { return TextReader(text).prev(pos); }

std::size_t word_end_right(const TextSnapshot& text, std::size_t pos) {
    TextReader r(text);
    const std::size_t size = r.size();
    if (pos >= size) return size;
    if (r.class_at(pos) == CharClass::Newline) return pos + 1;

    while (pos < size && r.class_at(pos) == CharClass::Whitespace) pos = r.next(pos);
    if (pos >= size || r.class_at(pos) == CharClass::Newline) return pos;

    const CharClass run = r.class_at(pos);
    while (pos < size && r.class_at(pos) == run) pos = r.next(pos);
    return pos;
}

std::size_t word_start_left(const TextSnapshot& text, std::size_t pos) {
    TextReader r(text);
    pos = std::min(pos, r.size());
    if (pos == 0) return 0;
    if (r.class_before(pos) == CharClass::Newline) return pos - 1;

    while (pos > 0 && r.class_before(pos) == CharClass::Whitespace) pos = r.prev(pos);
    if (pos == 0 || r.class_before(pos) == CharClass::Newline) return pos;

    const CharClass run = r.class_before(pos);
    while (pos > 0 && r.class_before(pos) == run) pos = r.prev(pos);
    return pos;
}

TextRange word_at(const TextSnapshot& text, std::size_t pos) {
    TextReader r(text);
    pos = std::min(pos, r.size());
    const bool word_after = pos < r.size() && r.class_at(pos) == CharClass::Word;
    const bool word_before = pos > 0 && r.class_before(pos) == CharClass::Word;
    if (!word_after && !word_before) return {pos, pos};

    std::size_t start = pos;
    while (start > 0 && r.class_before(start) == CharClass::Word) start = r.prev(start);
    std::size_t end = pos;
    while (end < r.size() && r.class_at(end) == CharClass::Word) end = r.next(end);
    return {start, end};
}

bool is_whole_word(const TextSnapshot& text, TextRange range) {
    TextReader r(text);
    if (range.start > 0 && r.class_before(range.start) == CharClass::Word) return false;
    return range.end >= r.size() || r.class_at(range.end) != CharClass::Word;
}

std::size_t line_start_at(const TextSnapshot& text, std::size_t pos) {
    return text.line_start(text.line_of_offset(pos));
}

std::size_t line_end_at(const TextSnapshot& text, std::size_t pos) {
    return text.line_end(text.line_of_offset(pos));
}

std::size_t smart_home(const TextSnapshot& text, std::size_t pos) {
    const std::size_t start = line_start_at(text, pos);
    const std::size_t end = line_end_at(text, pos);
    TextReader r(text);
    std::size_t indent_end = start;
    while (indent_end < end && r.class_at(indent_end) == CharClass::Whitespace)
        indent_end = r.next(indent_end);
    return pos == indent_end ? start : indent_end;
}

}  // namespace b3ed
