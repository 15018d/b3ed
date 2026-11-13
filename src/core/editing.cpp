// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/editing.hpp"

#include <algorithm>
#include <string>
#include <vector>

#include "core/text_nav.hpp"
#include "core/grapheme.hpp"
#include "core/indent.hpp"
#include "core/utf8.hpp"

namespace b3ed::editing {
namespace {

template <class Fn>
SelectionSet transform(const SelectionSet& sels, const Fn& fn) {
    std::vector<Selection> out;
    out.reserve(sels.size());
    for (const Selection& s : sels) out.push_back(fn(s));
    return SelectionSet(std::move(out), sels.primary_index());
}

std::size_t motion_target(const TextSnapshot& text, std::size_t head, Motion m) {
    switch (m) {
        case Motion::CharLeft: return prev_char(text, head);
        case Motion::CharRight: return next_char(text, head);
        case Motion::WordLeft: return word_start_left(text, head);
        case Motion::WordRight: return word_end_right(text, head);
        case Motion::LineStart: return line_start_at(text, head);
        case Motion::SmartHome: return smart_home(text, head);
        case Motion::LineEnd: return grapheme::floor(text, line_end_at(text, head));
        case Motion::DocumentStart: return 0;
        case Motion::DocumentEnd: return text.size();
    }
    return head;
}

// Замена диапазона, привязанная к выделению с индексом sel.
struct Replacement {
    TextRange range;
    std::string_view text;
    std::size_t sel;
};

// Применить замены (по одной на выделение) как одну правку документа и поставить
// каретки после вставленного текста. Пересекающиеся диапазоны (два Backspace
// у соседних кареток) склеиваются.
Status apply_replacements(Document& doc, SelectionSet& sels, std::vector<Replacement> reps,
                          UndoGroup group) {
    std::ranges::stable_sort(reps, [](const Replacement& a, const Replacement& b) {
        return a.range.start < b.range.start;
    });
    std::vector<Replacement> merged;
    std::vector<std::string> joined;  // тексты склеенных замен (редкий случай)
    joined.reserve(reps.size());
    for (const Replacement& r : reps) {
        if (!merged.empty() && r.range.start < merged.back().range.end) {
            Replacement& m = merged.back();
            m.range.end = std::max(m.range.end, r.range.end);
            if (r.sel == sels.primary_index()) m.sel = r.sel;
            if (!r.text.empty()) {
                joined.emplace_back(std::string(m.text) + std::string(r.text));
                m.text = joined.back();
            }
            continue;
        }
        merged.push_back(r);
    }

    std::vector<TextEdit> edits;
    std::vector<Selection> after;
    edits.reserve(merged.size());
    after.reserve(merged.size());
    std::size_t removed = 0;
    std::size_t inserted = 0;
    std::size_t primary = 0;
    for (const Replacement& r : merged) {
        edits.push_back({r.range.start, r.range.length(), r.text});
        // Позиция в новом тексте: start − удалённое левее + вставленное левее + свой текст.
        const std::size_t caret = r.range.start - removed + inserted + r.text.size();
        if (r.sel == sels.primary_index()) primary = after.size();
        after.push_back(Selection::caret(caret));
        removed += r.range.length();
        inserted += r.text.size();
    }

    SelectionSet next(std::move(after), primary);
    if (auto st = doc.apply(edits, EditOptions{.group = group,
                                                .selections_before = sels,
                                                .selections_after = next});
        !st)
        return st;
    sels = std::move(next);
    return {};
}

// Удаление: непустое выделение удаляется целиком, у каретки — диапазон [range_of(head)).
template <class RangeFn>
Status delete_ranges(Document& doc, SelectionSet& sels, UndoGroup group, const RangeFn& range_of) {
    std::vector<Replacement> reps;
    reps.reserve(sels.size());
    for (std::size_t i = 0; i < sels.size(); ++i) {
        const Selection& s = sels[i];
        const TextRange r = s.empty() ? range_of(s.head)
            : TextRange{grapheme::floor(doc.text(), s.start()), grapheme::ceil(doc.text(), s.end())};
        reps.push_back({r, {}, i});
    }
    // Нечего удалять (Backspace в начале документа): все выделения пусты, менять нечего.
    if (std::ranges::all_of(reps, [](const Replacement& r) { return r.range.empty(); })) return {};
    return apply_replacements(doc, sels, std::move(reps), group);
}

bool is_space_like(char32_t cp) {
    const CharClass c = classify(cp);
    return c == CharClass::Whitespace || c == CharClass::Newline;
}

}  // namespace

// ------------------------------------------------------------------ движение

SelectionSet move(const TextSnapshot& text, const SelectionSet& sels, Motion motion, bool extend) {
    return transform(sels, [&](const Selection& s) {
        if (!extend && !s.empty()) {
            if (motion == Motion::CharLeft) return Selection::caret(grapheme::floor(text, s.start()));
            if (motion == Motion::CharRight) return Selection::caret(grapheme::ceil(text, s.end()));
        }
        const std::size_t target = motion_target(text, s.head, motion);
        if (!extend) return Selection::caret(target);
        const auto anchor = target >= s.anchor ? grapheme::floor(text, s.anchor) : grapheme::ceil(text, s.anchor);
        return Selection::range(anchor, target);
    });
}

// ------------------------------------------------------------------ выделение

SelectionSet select_all(const TextSnapshot& text) {
    return SelectionSet(Selection::range(0, text.size()));
}

SelectionSet expand_to_lines(const TextSnapshot& text, const SelectionSet& sels) {
    return transform(sels, [&](const Selection& s) {
        const std::size_t first = text.line_of_offset(s.start());
        const std::size_t last = text.line_of_offset(s.end());
        return Selection::range(text.line_start(first), text.line_start(last + 1));
    });
}

SelectionSet expand_to_words(const TextSnapshot& text, const SelectionSet& sels) {
    return transform(sels, [&](const Selection& s) {
        if (!s.empty()) return s;
        const TextRange w = word_at(text, s.head);
        return Selection::range(w.start, w.end);
    });
}

SelectionSet split_into_lines(const TextSnapshot& text, const SelectionSet& sels) {
    std::vector<Selection> out;
    std::size_t primary = 0;
    for (std::size_t i = 0; i < sels.size(); ++i) {
        const Selection& s = sels[i];
        if (i == sels.primary_index()) primary = out.size();
        const std::size_t first = text.line_of_offset(s.start());
        const std::size_t last = text.line_of_offset(s.end());
        if (s.empty() || first == last) {
            out.push_back(s);
            continue;
        }
        for (std::size_t line = first; line <= last; ++line) {
            const std::size_t a = std::max(s.start(), text.line_start(line));
            const std::size_t b = std::min(s.end(), text.line_end(line));
            if (a < b) out.push_back(Selection::range(a, b));
        }
    }
    return SelectionSet(std::move(out), primary);
}

SelectionSet add_next_occurrence(const TextSnapshot& text, const SelectionSet& sels,
                                 const SearchOptions& options) {
    const Selection& p = sels.primary();
    if (p.empty()) return expand_to_words(text, sels);

    const std::string needle = text.substr(p.start(), p.length());
    const auto already_selected = [&](TextRange m) {
        return std::ranges::any_of(sels, [&](const Selection& s) {
            return s.start() == m.start && s.end() == m.end;
        });
    };

    // Ищем после основного, затем с начала документа; пропускаем уже выделенные.
    std::size_t from = p.end();
    bool wrapped = false;
    for (std::size_t guard = 0; guard <= sels.size() + 1; ++guard) {
        std::optional<TextRange> m = find_next(text, needle, from, options);
        if (!m) {
            if (wrapped) break;
            wrapped = true;
            from = 0;
            continue;
        }
        if (!already_selected(*m)) {
            SelectionSet out = sels;
            out.add(Selection::range(m->start, m->end));
            return out;
        }
        from = m->end;
    }
    return sels;  // все вхождения уже выделены
}

// ------------------------------------------------------------------ правки

Status insert_text(Document& doc, SelectionSet& sels, std::string_view text, UndoGroup group) {
    // Граница слова для undo: начало нового слова после пробела — новый шаг
    // ("hello world" отменяется по словам, как в Sublime).
    if (group == kTypingGroup && !text.empty()) {
        const TextSnapshot& t = doc.text();
        const std::size_t head = sels.primary().start();
        const char32_t typed = utf8::decode(text, 0).cp;
        if (head > 0 && !is_space_like(typed) && is_space_like(code_point_at(t, prev_char(t, head)).cp))
            doc.seal_undo_group();
    }
    std::vector<Replacement> reps;
    reps.reserve(sels.size());
    for (std::size_t i = 0; i < sels.size(); ++i)
        reps.push_back({{sels[i].start(), sels[i].end()}, text, i});
    return apply_replacements(doc, sels, std::move(reps), group);
}

Status insert_texts(Document& doc, SelectionSet& sels, std::span<const std::string_view> texts,
                    UndoGroup group) {
    if (texts.size() != sels.size())
        return Error{0, "insert_texts: number of texts does not match number of selections"};
    std::vector<Replacement> reps;
    reps.reserve(sels.size());
    for (std::size_t i = 0; i < sels.size(); ++i)
        reps.push_back({{sels[i].start(), sels[i].end()}, texts[i], i});
    return apply_replacements(doc, sels, std::move(reps), group);
}

Status delete_backward(Document& doc, SelectionSet& sels, int indent_width, bool delete_pairs) {
    const TextSnapshot& t = doc.text();
    return delete_ranges(doc, sels, kDeleteBackwardGroup,
                         [&](std::size_t h) {
                             if (delete_pairs) {
                                 if (const auto* pair = doc.auto_pairs().at_closer(h);
                                     pair && pair->open + 1 == h && grapheme::is_boundary(t, pair->open) &&
                                     grapheme::is_boundary(t, h) && grapheme::is_boundary(t, h + 1))
                                     return TextRange{pair->open, h + 1};
                             }
                             if (indent_width > 0) {
                                 const auto stop = previous_indent_stop(t, h, indent_width);
                                 if (stop < h && grapheme::floor(t, h) == h) return TextRange{stop, h};
                             }
                             return grapheme::backward_range(t, h);
                         });
}

Status delete_forward(Document& doc, SelectionSet& sels) {
    const TextSnapshot& t = doc.text();
    return delete_ranges(doc, sels, kDeleteForwardGroup,
                         [&](std::size_t h) { return grapheme::forward_range(t, h); });
}

Status delete_word_backward(Document& doc, SelectionSet& sels) {
    const TextSnapshot& t = doc.text();
    return delete_ranges(doc, sels, kNoUndoGroup,
                         [&](std::size_t h) { return TextRange{word_start_left(t, h), grapheme::ceil(t, h)}; });
}

Status delete_word_forward(Document& doc, SelectionSet& sels) {
    const TextSnapshot& t = doc.text();
    return delete_ranges(doc, sels, kNoUndoGroup,
                         [&](std::size_t h) { return TextRange{grapheme::floor(t, h), word_end_right(t, h)}; });
}

bool undo(Document& doc, SelectionSet& sels) {
    const History::Entry* e = doc.history().peek_undo();
    if (!e) return false;
    const std::optional<SelectionSet> restore = e->selections_before;
    const std::vector<TextChange> inverse = inverse_changes(e->changes);
    doc.undo();
    if (restore) {
        sels = *restore;
    } else {
        sels.map_through(inverse);
    }
    sels.clamp(doc.text().size());
    return true;
}

bool redo(Document& doc, SelectionSet& sels) {
    const History::Entry* e = doc.history().peek_redo();
    if (!e) return false;
    const std::optional<SelectionSet> restore = e->selections_after;
    const std::vector<TextChange> changes = e->changes;
    doc.redo();
    if (restore) {
        sels = *restore;
    } else {
        sels.map_through(changes);
    }
    sels.clamp(doc.text().size());
    return true;
}

}  // namespace b3ed::editing
