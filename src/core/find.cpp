// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/find.hpp"

#include <algorithm>
#include <utility>

#include "core/utf8.hpp"

namespace b3ed {
namespace {

constexpr std::size_t kMaxLineText = 300;  // столько байт строки показываем в результатах

SearchOptions plain_options(const FindQuery& q) {
    return SearchOptions{.case_sensitive = q.case_sensitive, .whole_word = q.whole_word};
}

// Граница кодовой точки не дальше pos (влево).
std::size_t floor_boundary(std::string_view s, std::size_t pos) {
    pos = std::min(pos, s.size());
    while (pos > 0 && pos < s.size() && (static_cast<unsigned char>(s[pos]) & 0xC0U) == 0x80U) --pos;
    return pos;
}

}  // namespace

Result<Finder> Finder::create(const FindQuery& query) {
    Finder f;
    f.query_ = query;
    if (query.regex && !query.pattern.empty()) {
        auto rx = Regex::compile(query.pattern, RegexOptions{
                                                    .case_sensitive = query.case_sensitive,
                                                    .whole_word = query.whole_word,
                                                    .dot_all = false,
                                                    .cancellable = true,
                                                });
        if (!rx) return Error{rx.error()};
        f.regex_.emplace(std::move(*rx));
    }
    return f;
}

Status Finder::visit(const TextSnapshot& text, TextRange range,
                     const std::function<bool(TextRange)>& fn, const std::stop_token& stop) const {
    if (stop.stop_requested()) return Error{0, "Search cancelled"};
    if (query_.pattern.empty()) return {};
    const auto take = [&](TextRange r) { return r.empty() || fn(r); };
    if (regex_) {
        if (const auto status = for_each_regex_match(
                text, *regex_, range, [&](const RegexMatch& match) { return take(match.range()); },
                std::size_t{1} << 20U, stop);
            !status)
            return status;
    } else {
        for_each_match(text, query_.pattern, range, plain_options(query_), false, take, stop);
    }
    if (stop.stop_requested()) return Error{0, "Search cancelled"};
    return {};
}

Result<std::vector<TextRange>> Finder::find_all(const TextSnapshot& text, TextRange range,
                                                std::size_t limit, bool* truncated,
                                                const std::stop_token& stop) const {
    std::vector<TextRange> out;
    if (truncated) *truncated = false;
    if (query_.pattern.empty() || limit == 0) return out;
    const auto take = [&](TextRange r) {
        if (out.size() >= limit) {
            if (truncated) *truncated = true;
            return false;
        }
        out.push_back(r);
        return true;
    };
    if (const auto status = visit(text, range, take, stop); !status) return status.error();
    return out;
}

Result<std::optional<TextRange>> Finder::find_next(const TextSnapshot& text, std::size_t from,
                                                   bool wrap, const std::stop_token& stop) const {
    if (query_.pattern.empty()) return std::optional<TextRange>{};
    const auto first_in = [&](TextRange range) -> Result<std::optional<TextRange>> {
        std::optional<TextRange> found;
        const auto status = visit(
            text, range,
            [&](TextRange match) {
                found = match;
                return false;
            },
            stop);
        if (!status) return status.error();
        return found;
    };
    auto r = first_in({std::min(from, text.size()), text.size()});
    if (!r || r->has_value() || !wrap) return r;
    return first_in({0, text.size()});  // с начала документа
}

Result<std::optional<TextRange>> Finder::find_prev(const TextSnapshot& text, std::size_t before,
                                                   bool wrap, const std::stop_token& stop) const {
    if (query_.pattern.empty()) return std::optional<TextRange>{};
    // Последнее совпадение, заканчивающееся не позже before (иначе — последнее в документе).
    std::optional<TextRange> best;
    std::optional<TextRange> last;
    const auto status = visit(
        text, {0, text.size()},
        [&](TextRange match) {
            last = match;
            if (match.end <= before && match.start < before) best = match;
            // Полный субъект сохраняет контекст lookahead/$ и неперекрывающуюся семантику.
            return match.start < before || (!best && wrap);
        },
        stop);
    if (!status) return status.error();
    if (best) return best;
    return wrap ? last : std::nullopt;
}

Result<std::vector<TextReplacement>> Finder::plan_replace(const TextSnapshot& text, std::string_view replacement,
                                                          TextRange range, std::size_t limit) const {
    if (query_.pattern.empty()) return std::vector<TextReplacement>{};
    if (regex_) return plan_regex_replace(text, *regex_, replacement, range, limit);
    return b3ed::plan_replace(text, query_.pattern, replacement, plain_options(query_), range, limit);
}

Result<bool> Finder::replace_selected(Document& document, SelectionSet& selections,
                                      std::string_view replacement) const {
    const auto text = document.snapshot();
    const auto& selection = selections.primary();
    const TextRange selected{selection.start(), selection.end()};
    const auto match = find_next(text, selected.start, false);
    if (!match) return match.error();
    if (!*match || **match != selected) return false;
    // Конец выделения не является концом regex-субъекта: lookahead, $, \b и
    // группы за пределами потреблённого совпадения должны видеть оставшийся текст.
    const auto plan = plan_replace(text, replacement, {selected.start, text.size()}, 1);
    if (!plan) return plan.error();
    if (plan->size() != 1 || plan->front().range != selected) return false;
    // Каретка задаётся в исходных координатах и переносится ровно один раз.
    // В Undo остаётся исходное выделение, в Redo — каретка после вставки.
    const auto& edit = plan->front();
    const auto primary = selections.primary_index();
    std::vector<Selection> mapped(selections.begin(), selections.end());
    mapped[primary] = Selection::caret(selected.end);
    SelectionSet after(std::move(mapped), primary);
    const TextChange change{edit.range.start, edit.range.length(), edit.text.size()};
    after.map_through(std::span(&change, 1));
    const TextEdit replacement_edit{edit.range.start, edit.range.length(), edit.text};
    if (const auto status = document.apply(std::span(&replacement_edit, 1),
            {.selections_before = selections, .selections_after = after}); !status)
        return status.error();
    selections = std::move(after);
    return true;
}

std::vector<LineHit> line_hits(const TextSnapshot& text, const std::vector<TextRange>& matches) {
    std::vector<LineHit> out;
    out.reserve(matches.size());
    auto cached_line = static_cast<std::size_t>(-1);
    std::string line_text;
    std::size_t line_start = 0;
    for (const TextRange& m : matches) {
        const std::size_t line = text.line_of_offset(m.start);
        if (line != cached_line) {
            cached_line = line;
            line_start = text.line_start(line);
            const std::size_t next = line + 1 < text.line_count() ? text.line_start(line + 1) : text.size();
            line_text = text.substr(line_start, next - line_start);
            while (!line_text.empty() && (line_text.back() == '\n' || line_text.back() == '\r')) line_text.pop_back();
        }
        LineHit h;
        h.line = line;
        h.column = m.start - line_start;
        h.match_end = position_of(text, m.end);
        h.length = std::min(m.length(), line_text.size() - std::min(h.column, line_text.size()));
        // Длинная строка (минифицированный JS) — окно вокруг совпадения, по границам символов.
        if (line_text.size() <= kMaxLineText) {
            h.line_text = line_text;
            h.text_offset = h.column;
        } else {
            const std::size_t from = floor_boundary(line_text, h.column > kMaxLineText / 3 ? h.column - (kMaxLineText / 3) : 0);
            const std::size_t to = floor_boundary(line_text, from + kMaxLineText);
            h.line_text = line_text.substr(from, to - from);
            h.text_offset = h.column - from;
            h.length = std::min(h.length, h.line_text.size() - std::min(h.text_offset, h.line_text.size()));
        }
        out.push_back(std::move(h));
    }
    return out;
}

}  // namespace b3ed
