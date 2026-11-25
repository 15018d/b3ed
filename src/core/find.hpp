// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Поиск «как в панели поиска»: один запрос (текст или регулярное выражение, регистр,
// целое слово) поверх search/regex/replace. Поиск и планы замен работают над
// снапшотом (UI/фон); замена выделения меняет Document в вызывающем потоке.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/regex.hpp"
#include "core/find_query.hpp"
#include "core/replace.hpp"
#include "core/result.hpp"
#include "core/text_position.hpp"

namespace b3ed {

// Скомпилированный запрос (регулярка компилируется один раз). Ошибка — неверный шаблон.
class Finder {
public:
    static Result<Finder> create(const FindQuery& query);

    const FindQuery& query() const noexcept { return query_; }
    // Все совпадения в range по возрастанию, не больше limit (truncated — упёрлись).
    Result<std::vector<TextRange>> find_all(const TextSnapshot& text, TextRange range,
                                            std::size_t limit, bool* truncated = nullptr,
                                            const std::stop_token& stop = {}) const;
    // Следующее совпадение с позиции from (по кругу, если wrap); пустые совпадения пропускаются.
    Result<std::optional<TextRange>> find_next(const TextSnapshot& text, std::size_t from,
                                               bool wrap, const std::stop_token& stop = {},
                                               std::optional<TextRange> scope = std::nullopt) const;
    Result<std::optional<TextRange>> find_prev(const TextSnapshot& text, std::size_t before,
                                               bool wrap, const std::stop_token& stop = {},
                                               std::optional<TextRange> scope = std::nullopt) const;
    // План замены совпадений в range (regex: $1, \U…\E; иначе — буквально).
    Result<std::vector<TextReplacement>> plan_replace(const TextSnapshot& text,
                                                      std::string_view replacement, TextRange range,
                                                      std::size_t limit = kNoLimit,
                                                      const std::stop_token& stop = {},
                                                      std::size_t max_bytes = kNoLimit) const;
    // Заменить только точное совпадение в основном выделении. Regex видит полный
    // контекст документа; выделения и история переносятся из исходных координат.
    // Основное выделение становится кареткой в конце вставки; остальные переносятся.
    // false — выделение не совпадает с запросом, текст и история не меняются.
    Result<bool> replace_selected(Document& document, SelectionSet& selections,
                                  std::string_view replacement) const;

private:
    Status visit(const TextSnapshot& text, TextRange range,
                 const std::function<bool(TextRange)>& fn, const std::stop_token& stop) const;
    FindQuery query_;
    std::optional<Regex> regex_;
};

// Совпадение для списка результатов: строка (с 0), позиция в ней и текст строки.
struct LineHit {
    std::size_t line = 0;
    std::size_t column = 0;  // байт от начала строки
    TextPosition match_end;  // полный конец совпадения, независимо от обрезки предпросмотра
    std::size_t length = 0;  // длина подсветки в предпросмотре, может быть меньше совпадения
    std::string line_text;   // без перевода строки; длинные — обрезаны вокруг совпадения
    std::size_t text_offset = 0;  // где совпадение в line_text
    friend bool operator==(const LineHit&, const LineHit&) = default;
};
std::vector<LineHit> line_hits(const TextSnapshot& text, const std::vector<TextRange>& matches);

}  // namespace b3ed
