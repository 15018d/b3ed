// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Внутреннее чтение кодовых точек из снапшота с кешем куска, без копирования текста.
#include <algorithm>
#include "core/text_nav.hpp"
#include "core/utf8.hpp"

namespace b3ed::text_detail {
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

}  // namespace b3ed::text_detail
