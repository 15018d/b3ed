// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/editor_controller.hpp"
#if B3ED_WITH_TOOLS
#include "core/markdown_edit.hpp"
#endif
#include "core/comments.hpp"
#include "core/grapheme.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/editing.hpp"
#include "core/replace.hpp"
#include "core/text_nav.hpp"

namespace b3ed::ui {
namespace {

// Сколько байт строки передаём на раскладку (измеритель сам режет ещё короче).
constexpr std::size_t kMaxLineCopy = std::size_t{256} * 1024;

std::size_t goal_from_x(float x) noexcept { return static_cast<std::size_t>(std::lround(std::max(0.0F, x) * 64.0F)); }
float x_from_goal(std::size_t goal) noexcept { return static_cast<float>(goal) / 64.0F; }

std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> out;
    if (text.ends_with('\n')) text.remove_suffix(1);
    std::size_t pos = 0;
    for (;;) {
        const std::size_t nl = text.find('\n', pos);
        out.push_back(text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos));
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    return out;
}

}  // namespace

EditorController::EditorController(std::shared_ptr<Document> doc, TextMeasurer& measurer, Clipboard& clipboard,
                                   EditorOptions options)
    : doc_(std::move(doc)), measurer_(&measurer), clipboard_(&clipboard), options_(options), wrap_(measurer) {
    wrap_.reset(doc_->text());
#if B3ED_WITH_TOOLS
    syntax_indent_.reset(options.indent_syntax);
#endif
    doc_changed_ = doc_->on_change().connect([this](const DocumentChange& c) {
        keyboard_column_.reset();
        // Карту переноса обновляем при ЛЮБОЙ правке (и своей тоже)...
        wrap_.on_change(c.before, c.after, c.changes);
#if B3ED_WITH_TOOLS
        syntax_indent_.invalidate(c.changes);
        xml_edit_.invalidate(c.changes);
#endif
        if (!snippet_.applying()) {
            if (own_edit_ && c.cause != ChangeCause::Edit) snippet_.restore(doc_->history().current_state());
            else snippet_.cancel();
        }
        decorations_.reset();
        if (!highlights_.empty()) map_highlights(c.changes);
        // Подчёркивания: позиция внутри удалённого — к краю правки (начало — к её началу,
        // конец — к концу вставки).
        for (const TextChange& ch : c.changes) {
            const std::size_t old_end = ch.offset + ch.old_length;
            const auto map = [&](std::size_t p, bool end) {
                const bool end_inside = end && p == ch.offset && p < old_end;  // конец у начала удаляемого
                if (p <= ch.offset && !end_inside) return p;
                if (p >= old_end) return p - ch.old_length + ch.new_length;
                return end ? ch.offset + ch.new_length : ch.offset;
            };
            for (Underline& u : underlines_) {
                u.range.start = map(u.range.start, false);
                u.range.end = std::max(u.range.start, map(u.range.end, true));
            }
        }
        touch();
        // ...а курсоры переносим только для чужих правок (другой вид, плагин, перезагрузка):
        // свои операции ставят курсоры сами.
        if (own_edit_) return;
        sels_.map_through(c.changes);
        sels_.clamp(doc_->text().size());
        align_selections();
    });
}

void EditorController::set_highlights(std::vector<TextRange> ranges) {
    highlights_ = std::move(ranges);
    touch();
}

void EditorController::set_underlines(std::vector<Underline> underlines) {
    if (underlines == underlines_) return;
    underlines_ = std::move(underlines);
    touch();
}

void EditorController::set_decorations(std::shared_ptr<const std::vector<TextDecoration>> decorations) {
    if (decorations_ == decorations) return;
    decorations_ = std::move(decorations);
    touch();
}

void EditorController::map_highlights(std::span<const TextChange> changes) {
    // Изменения — последовательно, каждое в координатах после предыдущих.
    for (const TextChange& ch : changes) {
        const std::size_t old_end = ch.offset + ch.old_length;
        std::erase_if(highlights_, [&](const TextRange& r) { return r.end > ch.offset && r.start < old_end; });
        for (TextRange& r : highlights_) {
            if (r.start >= old_end) {
                r.start = r.start - ch.old_length + ch.new_length;
                r.end = r.end - ch.old_length + ch.new_length;
            }
        }
    }
}

void EditorController::set_selections(SelectionSet sels) {
    keyboard_column_.reset();
    sels_ = std::move(sels);
    sels_.clamp(doc_->text().size());
    occurrence_whole_word_ = false;
    touch();
}

void EditorController::set_options(const EditorOptions& options) {
    const bool wrap_changed = options.word_wrap != options_.word_wrap;
    const bool tab_changed = options.indent.width != options_.indent.width;
#if B3ED_WITH_TOOLS
    if (options.indent_syntax != options_.indent_syntax) {
        syntax_indent_.reset(options.indent_syntax);
        xml_edit_.reset();
    }
#endif
    options_ = options;
    if (tab_changed) {
        // Таб рисуется шириной отступа вида: раскладка и перенос — заново.
        measurer_->set_tab_width(options.indent.width);
        invalidate_layout();
    }
    if (wrap_changed) {
        update_wrap_width();
        scroll_x_ = 0;
        reveal_primary();
    }
    touch();
}

void EditorController::invalidate_layout() {
    wrap_.reset(doc_->text());
    update_wrap_width();
    scroll_to(scroll_x_, scroll_y_);
    touch();
}

void EditorController::update_wrap_width() {
    keyboard_column_.reset();
    // Ширина переноса — область текста минус ячейка (чтобы каретка в конце ряда была видна).
    const float w = options_.word_wrap ? std::max(measurer_->cell_width() * 8, view_w_ - measurer_->cell_width()) : 0;
    wrap_.set_width(view_w_ > 0 ? w : 0, doc_->text());
}

// ------------------------------------------------------------------ геометрия

std::string EditorController::line_text(std::size_t line) const {
    const TextSnapshot& t = doc_->text();
    const std::size_t start = t.line_start(line);
    return t.substr(start, std::min(t.line_end(line) - start, kMaxLineCopy));
}

const LineWrap& EditorController::line_wrap(std::size_t line) { return wrap_.wrap(doc_->text(), line); }

float EditorController::line_x(std::size_t offset) {
    const TextSnapshot& t = doc_->text();
    const std::size_t line = t.line_of_offset(offset);
    const std::string text = line_text(line);
    return measurer_->layout(text).x_of(offset - t.line_start(line));
}

float EditorController::visual_x(const Selection& selection) {
    const auto offset = selection.head;
    const TextSnapshot& t = doc_->text();
    const std::size_t line = t.line_of_offset(offset);
    const LineWrap& w = line_wrap(line);  // до layout(): wrap() тоже раскладывает строку
    const std::string text = line_text(line);
    return w.x_in_row(measurer_->layout(text), offset - t.line_start(line), selection.row_end);
}

std::size_t EditorController::visual_row(const Selection& selection) {
    const auto offset = selection.head;
    const TextSnapshot& t = doc_->text();
    const std::size_t line = t.line_of_offset(offset);
    const std::size_t row_in_line =
        line_wrap(line).row_of(offset - t.line_start(line), selection.row_end);
    return wrap_.first_row(line) + row_in_line;
}

Selection EditorController::caret_at_row(std::size_t row, float x, bool include_end) {
    const TextSnapshot& t = doc_->text();
    const std::size_t line = wrap_.line_of_row(row);
    const LineWrap& w = line_wrap(line);
    const std::size_t r = std::min(row - std::min(row, wrap_.first_row(line)), w.rows() - 1);
    const std::string text = line_text(line);
    const std::size_t byte = w.hit(measurer_->layout(text), r, x, include_end);
    auto selection = Selection::caret(grapheme::floor(
        t, t.line_start(line) + std::min(byte, t.line_end(line) - t.line_start(line))));
    selection.row_end = r + 1 < w.rows() && selection.head - t.line_start(line) == w.starts[r + 1];
    return selection;
}

float EditorController::line_top(std::size_t line) const {
    return static_cast<float>(wrap_.first_row(line)) * measurer_->line_height();
}

std::size_t EditorController::line_at_y(float doc_y) const {
    if (doc_y <= 0) return 0;
    const auto row = static_cast<std::size_t>(doc_y / measurer_->line_height());
    return wrap_.line_of_row(std::min(row, wrap_.total_rows() - 1));
}

std::size_t EditorController::first_row(std::size_t line) const { return wrap_.first_row(line); }

std::pair<std::size_t, std::size_t> EditorController::visible_lines() const {
    return {line_at_y(scroll_y_), line_at_y(scroll_y_ + view_h_)};
}

std::size_t EditorController::offset_at(float x, float y) {
    const float doc_y = std::max(0.0F, y + scroll_y_);
    const auto row = std::min(static_cast<std::size_t>(doc_y / measurer_->line_height()), wrap_.total_rows() - 1);
    return caret_at_row(row, x + scroll_x_).head;
}

EditorController::CaretRect EditorController::primary_caret_rect() {
    const Selection& head = sels_.primary();
    const float lh = measurer_->line_height();
    return {visual_x(head) - scroll_x_, (static_cast<float>(visual_row(head)) * lh) - scroll_y_, 2, lh};
}

void EditorController::set_viewport(float width, float height) {
    if (width == view_w_ && height == view_h_) return;
    view_w_ = width;
    view_h_ = height;
    update_wrap_width();
    scroll_to(scroll_x_, scroll_y_);  // перепроверить пределы
    touch();
}

void EditorController::scroll_to(float x, float y) {
    const float lh = measurer_->line_height();
    const auto rows = static_cast<float>(wrap_.total_rows());
    const float max_y = options_.scroll_beyond_last_line ? (rows - 1) * lh : std::max(0.0F, (rows * lh) - view_h_);
    const float nx = wrap_.enabled() ? 0.0F : std::max(0.0F, x);  // при переносе горизонтальной прокрутки нет
    const float ny = std::clamp(y, 0.0F, std::max(0.0F, max_y));
    if (nx != scroll_x_ || ny != scroll_y_) {
        scroll_x_ = nx;
        scroll_y_ = ny;
        touch();
    }
}

void EditorController::scroll_by(float dx, float dy) { scroll_to(scroll_x_ + dx, scroll_y_ + dy); }

void EditorController::reveal_primary(std::optional<float> margin_lines) {
    if (view_h_ <= 0 || view_w_ <= 0) return;
    const Selection& head = sels_.primary();
    const float lh = measurer_->line_height();
    const float top = static_cast<float>(visual_row(head)) * lh;
    const float margin =
        std::max(0.0F, std::min(margin_lines.value_or(options_.scroll_margin_lines) * lh, (view_h_ - lh) / 2));
    float y = std::min(scroll_y_, top - margin);
    if (top + lh + margin > y + view_h_) y = top + lh + margin - view_h_;

    const float x = visual_x(head);
    const float margin_x = std::min(4 * measurer_->cell_width(), view_w_ / 3);
    float sx = std::min(scroll_x_, x - margin_x);
    if (x + margin_x > sx + view_w_) sx = x + margin_x - view_w_;
    scroll_to(sx, y);
}

// ------------------------------------------------------------------ команды

bool EditorController::commit(const Status& st) {
    if (!st) {
        last_error_ = st.error().message;
        touch();
        return false;
    }
    last_error_.clear();
    after_edit();
    return true;
}

void EditorController::align_selections() {
    const auto& text = doc_->text();
    const bool aligned = std::ranges::all_of(sels_, [&](const Selection& s) {
        return grapheme::is_boundary(text, s.head) && (s.empty() || grapheme::is_boundary(text, s.anchor));
    });
    if (aligned) return;
    std::vector<Selection> adjusted; adjusted.reserve(sels_.size());
    for (const auto& s : sels_) {
        if (s.empty()) { adjusted.push_back(Selection::caret(grapheme::ceil(text, s.head))); continue; }
        const auto start = grapheme::floor(text, s.start());
        const auto end = grapheme::ceil(text, s.end());
        adjusted.push_back(s.reversed() ? Selection::range(end, start) : Selection::range(start, end));
    }
    sels_ = SelectionSet(std::move(adjusted), sels_.primary_index());
}

void EditorController::after_edit() {
    keyboard_column_.reset();
    align_selections();
    occurrence_whole_word_ = occurrence_whole_word_ && sels_.size() > 1;
    reveal_primary();
    touch();
}

void EditorController::type(std::string_view text) {
    if (!text.empty() && snippet_edit(SnippetEdit::Insert, std::span(&text, 1))) return;
#if B3ED_WITH_TOOLS
    syntax_indent_.begin_input();
    xml_edit_.begin_input();
    const bool smart = options_.auto_indent && options_.smart_indent && options_.indent_syntax != IndentSyntax::None;
    const bool xml = options_.indent_syntax == IndentSyntax::Xml;
    if (xml && text == ">" && (options_.auto_match_enabled || smart) && !doc_->read_only()) {
        align_selections();
        if (type_xml_greater()) { preedit_.clear(); preedit_cursor_ = 0; return; }
    }
    if (smart && !text.empty() && !doc_->read_only() && text != ")" && text != "]" && text != "}" && text != ">") {
        if (xml) xml_edit_.warm(doc_->text(), sels_.primary().start());
        else syntax_indent_.warm(doc_->text(), sels_.primary().start());
    }
    if ((options_.auto_match_enabled || smart) && text.size() == 1 && !doc_->read_only()) {
        align_selections();
        if (type_bracket(text.front())) {
            preedit_.clear();
            preedit_cursor_ = 0;
            return;
        }
    }
#endif
    insert_literal(text, editing::kTypingGroup);
}

void EditorController::insert(std::string_view text) {
    insert_literal(text, kNoUndoGroup);
}

void EditorController::insert_literal(std::string_view text, UndoGroup group) {
    preedit_.clear();
    preedit_cursor_ = 0;
    if (text.empty()) {
        touch();
        return;
    }
    if (snippet_edit(SnippetEdit::Insert, std::span(&text, 1))) return;
    if (!doc_->read_only()) align_selections();
    const ScopedFlag own(own_edit_);
    commit(editing::insert_text(*doc_, sels_, text, group));
}

#if B3ED_WITH_TOOLS
bool EditorController::type_bracket(char c) {
    const char close = closing_bracket(c);
    if (close == '\0' && c != ')' && c != ']' && c != '}') return false;
    if (close != '\0' && (!options_.auto_match_enabled || !doc_->auto_pairs().can_add(sels_.size()))) return false;
    const auto& t = doc_->text();
    const char pair_text[] = {c, close};
    const std::string_view typed(pair_text, 1);
    std::vector<TextEdit> edits;
    std::vector<Selection> after;
    std::vector<AutoPair> pairs;
    std::vector<std::string> replacements;
    replacements.reserve(sels_.size());
    edits.reserve(sels_.size() * 2);
    after.reserve(sels_.size());
    pairs.reserve(sels_.size());
    std::size_t removed = 0;
    std::size_t inserted = 0;
    bool handled = false;
    for (std::size_t i = 0; i < sels_.size(); ++i) {
        const auto& s = sels_[i];
        const auto start = s.start() - removed + inserted;
        const auto next = s.end() < t.size() ? t.at(s.end()) : '\0';
        const bool before_separator = next == '\0' || next == ' ' || next == '\t' || next == '\n' ||
            next == ')' || next == ']' || next == '}' || next == ',' || next == ';' || next == ':';
        if (close != '\0' && (!s.empty() || before_separator)) {
            if (s.empty()) {
                edits.push_back({s.start(), 0, std::string_view(pair_text, 2)});
                after.push_back(Selection::caret(start + 1));
            } else {
                // Две вставки вместо копирования выделенного текста (он может быть огромным).
                edits.push_back({s.start(), 0, typed});
                edits.push_back({s.end(), 0, std::string_view(pair_text + 1, 1)});
                const auto end = start + 1 + s.length();
                after.push_back(s.reversed() ? Selection::range(end, start + 1) : Selection::range(start + 1, end));
            }
            pairs.push_back({start, start + s.length() + 1});
            inserted += 2;
            handled = true;
        } else {
            const bool skip = options_.auto_match_enabled && s.empty() && next == c &&
                doc_->auto_pairs().at_closer(s.head) && grapheme::is_boundary(t, s.head + 1);
            std::optional<std::string> aligned;
            if (close == '\0' && s.empty() && options_.auto_indent && options_.smart_indent && single_selection_on_line(i))
                aligned = syntax_indent_.closing_indent(t, s.head, c);
            const auto line_start = line_start_at(t, s.start());
            if (aligned && *aligned != t.substr(line_start, s.start() - line_start)) {
                replacements.push_back(*aligned + (skip ? std::string{} : std::string(typed)));
                edits.push_back({line_start, s.start() - line_start, replacements.back()});
                after.push_back(Selection::caret(line_start - removed + inserted + aligned->size() + 1));
                removed += s.start() - line_start;
                inserted += replacements.back().size();
                handled = true;
                continue;
            }
            if (skip) {
                after.push_back(Selection::caret(start + 1));
                handled = true;
                continue;
            }
            edits.push_back({s.start(), s.length(), typed});
            after.push_back(Selection::caret(start + 1));
            inserted += 1;
            removed += s.length();
        }
    }
    if (!handled) return false;
    SelectionSet selections(std::move(after), sels_.primary_index());
    const ScopedFlag own(own_edit_);
    const auto status = doc_->apply(edits, {.selections_before = sels_, .selections_after = selections, .auto_pairs = pairs});
    if (status) sels_ = std::move(selections);
    commit(status);
    return true;
}

bool EditorController::single_selection_on_line(std::size_t index) const {
    const auto& text = doc_->text();
    const auto line = text.line_of_offset(sels_[index].start());
    return (index == 0 || text.line_of_offset(sels_[index - 1].end()) < line) &&
        (index + 1 == sels_.size() || text.line_of_offset(sels_[index + 1].start()) > line);
}

#endif
void EditorController::set_preedit(std::string text, int cursor) {
    preedit_ = std::move(text);
    preedit_cursor_ = cursor;
    touch();
}

void EditorController::apply_motion(EditorCommand cmd, bool extend) {
    using editing::Motion;
    Motion m = Motion::CharLeft;
    switch (cmd) {
        case EditorCommand::CursorLeft: case EditorCommand::SelectLeft: m = Motion::CharLeft; break;
        case EditorCommand::CursorRight: case EditorCommand::SelectRight: m = Motion::CharRight; break;
        case EditorCommand::CursorWordLeft: case EditorCommand::SelectWordLeft: m = Motion::WordLeft; break;
        case EditorCommand::CursorWordRight: case EditorCommand::SelectWordRight: m = Motion::WordRight; break;
        case EditorCommand::CursorHome: case EditorCommand::SelectHome: m = Motion::SmartHome; break;
        case EditorCommand::CursorEnd: case EditorCommand::SelectEnd: m = Motion::LineEnd; break;
        case EditorCommand::CursorDocumentStart: case EditorCommand::SelectDocumentStart: m = Motion::DocumentStart; break;
        case EditorCommand::CursorDocumentEnd: case EditorCommand::SelectDocumentEnd: m = Motion::DocumentEnd; break;
        default: return;
    }
    if (wrap_.enabled() && (m == Motion::SmartHome || m == Motion::LineEnd)) {
        std::vector<Selection> out;
        out.reserve(sels_.size());
        for (const Selection& s : sels_)
            out.push_back(row_boundary(s, m == Motion::LineEnd, extend));
        sels_ = SelectionSet(std::move(out), sels_.primary_index());
    } else {
        sels_ = editing::move(doc_->text(), sels_, m, extend);
    }
    occurrence_whole_word_ = false;
    reveal_primary();
    touch();
}

Selection EditorController::row_boundary(const Selection& selection, bool end, bool extend) {
    const auto& text = doc_->text();
    const auto line = text.line_of_offset(selection.head);
    const auto start = text.line_start(line);
    const auto& wrap = line_wrap(line);
    const auto row = wrap.row_of(selection.head - start, selection.row_end);
    const bool last = row + 1 == wrap.rows();
    const auto begin = start + wrap.starts[row];
    const auto finish = last ? text.line_end(line) : start + wrap.starts[row + 1];
    auto target = end ? finish : begin;
    // Умный Home сохраняется в первом ряду, если отступ помещается в нём.
    if (!end && row == 0) {
        const auto smart = smart_home(text, selection.head);
        if (smart < finish || (last && smart == finish)) target = smart;
    }
    target = grapheme::floor(text, target);
    auto anchor = target;
    if (extend) {
        anchor = target >= selection.anchor ? grapheme::floor(text, selection.anchor)
                                            : grapheme::ceil(text, selection.anchor);
    }
    auto result = Selection::range(anchor, target);
    result.row_end = end && !last;
    return result;
}

void EditorController::move_vertical(int rows, bool extend, std::optional<float> reveal_margin) {
    // Движение по ВИЗУАЛЬНЫМ рядам: в перенесённой строке стрелка вниз идёт на её
    // следующий ряд (как в VS Code/Sublime).
    const std::size_t total = wrap_.total_rows();
    std::vector<Selection> out;
    out.reserve(sels_.size());
    for (const Selection& s : sels_) {
        const float x = s.goal != Selection::kNoGoal ? x_from_goal(s.goal) : visual_x(s);
        const auto row = static_cast<long long>(visual_row(s));
        const long long target = row + rows;
        Selection next;
        if (target < 0) {
            next = Selection::caret(0);  // выше первого ряда — в начало документа
        } else if (std::cmp_greater_equal(target, total)) {
            next = Selection::caret(doc_->text().size());  // ниже последнего — в конец
        } else {
            next = caret_at_row(static_cast<std::size_t>(target), x, true);
        }
        next.anchor = extend ? s.anchor : next.head;
        next.goal = goal_from_x(x);
        out.push_back(next);
    }
    sels_ = SelectionSet(std::move(out), sels_.primary_index());
    occurrence_whole_word_ = false;
    reveal_primary(reveal_margin);
    touch();
}

void EditorController::add_cursor_vertical(int dir) {
    const Selection& base = dir < 0 ? sels_[0] : sels_[sels_.size() - 1];
    const float x = base.goal != Selection::kNoGoal ? x_from_goal(base.goal) : visual_x(base);
    const auto row = static_cast<long long>(visual_row(base)) + dir;
    if (row < 0 || std::cmp_greater_equal(row, wrap_.total_rows())) return;
    auto next = caret_at_row(static_cast<std::size_t>(row), x, true);
    next.goal = goal_from_x(x);
    sels_.add(next);
    reveal_primary();
    touch();
}

std::vector<std::size_t> EditorController::touched_lines() const {
    const TextSnapshot& t = doc_->text();
    std::vector<std::size_t> lines;
    for (const Selection& s : sels_) {
        const std::size_t first = t.line_of_offset(s.start());
        std::size_t last = t.line_of_offset(s.end());
        // Выделение, кончающееся в начале строки, эту строку не захватывает (как в редакторах).
        if (last > first && s.end() == t.line_start(last)) --last;
        for (std::size_t l = first; l <= last; ++l)
            if (lines.empty() || lines.back() < l) lines.push_back(l);
    }
    return lines;
}

void EditorController::newline() {
    if (snippet_active()) {
        std::vector<std::string> texts;
        for (const auto& selection : sels_) {
            const auto ws = leading_whitespace_to(doc_->text(), selection.start());
            texts.push_back("\n" + (options_.auto_indent ? doc_->text().substr(ws.start, ws.length()) : std::string{}));
        }
        const std::vector<std::string_view> views(texts.begin(), texts.end());
        if (snippet_edit(SnippetEdit::Insert, views)) return;
    }
#if B3ED_WITH_TOOLS
    syntax_indent_.begin_input();
    xml_edit_.begin_input();
#endif
    const TextSnapshot& t = doc_->text();
    std::vector<std::string> texts;
    texts.reserve(sels_.size());
    std::vector<Selection> after;
    after.reserve(sels_.size());
    std::vector<std::size_t> starts;
    std::vector<std::size_t> ends;
    ends.reserve(sels_.size());
    std::size_t removed = 0;
    std::size_t inserted = 0;
#if B3ED_WITH_TOOLS
    for (std::size_t i = 0; i < sels_.size(); ++i) {
        const auto& s = sels_[i];
#else
    for (const Selection& s : sels_) {
#endif
        std::string text = "\n";
        if (options_.auto_indent) {
            const TextRange ws = leading_whitespace_to(t, s.start());
            // Отступ — не дальше позиции курсора (Enter внутри отступа не удваивает его).
            text += t.substr(ws.start, std::min(ws.end, s.start()) - ws.start);
        }
#if B3ED_WITH_TOOLS
        auto begin = s.start();
        auto end = s.end();
        if (options_.auto_indent && options_.smart_indent && options_.indent_syntax == IndentSyntax::Markdown && s.empty() && single_selection_on_line(i)) {
            if (const auto markdown = markdown_break(t, s.start())) {
                begin = markdown->start; end = markdown->finish; text = markdown->text;
            }
        }
        const bool smart = options_.auto_indent && options_.smart_indent && options_.indent_syntax != IndentSyntax::None && options_.indent_syntax != IndentSyntax::Markdown;
        std::optional<SyntaxNewline> plan;
        if (smart && s.empty() && single_selection_on_line(i)) {
            plan = options_.indent_syntax == IndentSyntax::Xml
                ? xml_edit_.newline(t, s.start(), options_.indent, options_.indent_brackets)
                : syntax_indent_.newline(t, s.start(), options_.indent, options_.indent_brackets);
        }
        if (plan) text = "\n" + plan->indent;
        const auto caret = begin - removed + inserted + text.size();
        const bool expand_pair = !smart && options_.auto_indent && options_.indent_brackets && s.empty() && s.head > 0 &&
            s.head < t.size() && closing_bracket(t.at(s.head - 1)) != '\0' &&
            closing_bracket(t.at(s.head - 1)) == t.at(s.head) && grapheme::is_boundary(t, s.head + 1);
        if (plan && plan->closing_indent && grapheme::is_boundary(t, plan->trim_end + 1)) {
            text += "\n" + *plan->closing_indent;
            end = plan->trim_end;
            after.push_back(Selection::caret(caret));
        } else if (expand_pair) {
            const std::string unit = options_.indent.unit();
            const std::string outer = text;
            text += unit + outer;
            after.push_back(Selection::caret(caret + unit.size()));
        } else {
            after.push_back(Selection::caret(caret));
        }
#else
        const auto begin = s.start();
        const auto end = s.end();
        after.push_back(Selection::caret(begin - removed + inserted + text.size()));
#endif
        removed += end - begin;
        inserted += text.size();
        starts.push_back(begin);
        ends.push_back(end);
        texts.push_back(std::move(text));
    }
    std::vector<TextEdit> edits;
    edits.reserve(sels_.size());
    for (std::size_t i = 0; i < sels_.size(); ++i)
        edits.push_back({starts[i], ends[i] - starts[i], texts[i]});
    SelectionSet selections(std::move(after), sels_.primary_index());
    doc_->seal_undo_group();  // перевод строки — новый шаг undo
    const ScopedFlag own(own_edit_);
    const auto status = doc_->apply(edits, {.group = editing::kTypingGroup,
        .selections_before = sels_, .selections_after = selections,
    });
    if (status) sels_ = std::move(selections);
    commit(status);
}

void EditorController::indent() {
    const TextSnapshot& t = doc_->text();
    const bool multiline = std::ranges::any_of(sels_, [&](const Selection& s) {
        return t.line_of_offset(s.start()) != t.line_of_offset(s.end());
    });
    const std::string unit = options_.indent.unit();
    const ScopedFlag own(own_edit_);
    const auto lines = touched_lines();
#if B3ED_WITH_TOOLS
    const bool markdown_list = options_.smart_indent && options_.indent_syntax == IndentSyntax::Markdown && std::ranges::all_of(lines, [&](std::size_t line) {
        const auto start = t.line_start(line); const auto size = t.line_end(line) - start;
        return size <= 16384 && markdown_prefix(t.substr(start, size)) && markdown_prose_at(t, line);
    });
#else
    const bool markdown_list = false;
#endif
    if (multiline || markdown_list) {
        std::vector<TextReplacement> plan;
        for (const std::size_t line : touched_lines()) {
            if (t.line_start(line) == t.line_end(line)) continue;  // пустые строки не трогаем
            plan.push_back({{t.line_start(line), t.line_start(line)}, unit});
        }
        commit(apply_replacements(*doc_, sels_, plan));
        return;
    }
    // Вставка отступа до следующей позиции отступа (по визуальной колонке).
    std::vector<std::string> texts;
    for (const Selection& s : sels_) {
        if (options_.indent.use_tabs) {
            texts.emplace_back("\t");
            continue;
        }
        const auto column = static_cast<int>(std::lround(line_x(s.start()) / measurer_->cell_width()));
        const int w = std::max(1, options_.indent.width);
        texts.emplace_back(static_cast<std::size_t>(w - (column % w)), ' ');
    }
    std::vector<std::string_view> views(texts.begin(), texts.end());
    commit(editing::insert_texts(*doc_, sels_, views));
}

void EditorController::outdent() {
    const TextSnapshot& t = doc_->text();
    std::vector<TextReplacement> plan;
    for (const std::size_t line : touched_lines()) {
        const TextRange ws = leading_whitespace(t, line);
        // Пробел с комбинируемым знаком — уже часть графемы текста, не отступ.
        const auto end = grapheme::floor(t, ws.end);
        const auto start = previous_indent_stop(t, end, options_.indent.width);
        if (start < end) plan.push_back({{start, end}, {}});
    }
    if (plan.empty()) return;
    const ScopedFlag own(own_edit_);
    commit(apply_replacements(*doc_, sels_, plan));
}

#if B3ED_WITH_TOOLS
void EditorController::toggle_markdown_task() {
    const auto& text = doc_->text();
    std::vector<TextReplacement> edits;
    for (const auto line : touched_lines()) {
        const auto start = text.line_start(line); const auto size = text.line_end(line) - start;
        if (size > 16384 || !markdown_prose_at(text, line)) continue;
        const auto value = text.substr(start, size);
        const auto prefix = markdown_prefix(value);
        if (!prefix) continue;
        if (prefix->checkbox) {
            const auto at = start + *prefix->checkbox;
            edits.push_back({{at, at + 1}, value[*prefix->checkbox] == ' ' ? "x" : " "});
        } else {
            const auto at = start + prefix->finish;
            edits.push_back({{at, at}, "[ ] "});
        }
    }
    if (edits.empty()) return;
    const ScopedFlag own(own_edit_);
    commit(apply_replacements(*doc_, sels_, edits));
}

#endif

void EditorController::delete_lines() {
    const TextSnapshot& t = doc_->text();
    const std::vector<std::size_t> lines = touched_lines();
    std::vector<TextReplacement> plan;
    for (std::size_t i = 0; i < lines.size();) {
        std::size_t j = i;
        while (j + 1 < lines.size() && lines[j + 1] == lines[j] + 1) ++j;
        const std::size_t first = lines[i];
        const std::size_t last = lines[j];
        if (last + 1 < t.line_count()) {
            plan.push_back({{t.line_start(first), t.line_start(last + 1)}, {}});
        } else if (first > 0) {
            // Последняя строка без '\n' — удаляем перевод строки перед блоком.
            plan.push_back({{t.line_end(first - 1), t.size()}, {}});
        } else {
            plan.push_back({{0, t.size()}, {}});
        }
        i = j + 1;
    }
    const ScopedFlag own(own_edit_);
    commit(apply_replacements(*doc_, sels_, plan));
}

void EditorController::duplicate_lines() {
    const TextSnapshot& t = doc_->text();
    const std::vector<std::size_t> lines = touched_lines();
    std::vector<TextReplacement> plan;
    for (std::size_t i = 0; i < lines.size();) {
        std::size_t j = i;
        while (j + 1 < lines.size() && lines[j + 1] == lines[j] + 1) ++j;
        const std::size_t start = t.line_start(lines[i]);
        // Копия вставляется НАД блоком: курсоры (Bias::After) уходят в нижнюю копию.
        plan.push_back({{start, start}, t.substr(start, t.line_end(lines[j]) - start) + "\n"});
        i = j + 1;
    }
    const ScopedFlag own(own_edit_);
    commit(apply_replacements(*doc_, sels_, plan));
}

void EditorController::copy(bool cut) {
    const TextSnapshot& t = doc_->text();
    CopyInfo info;
    const bool all_empty = std::ranges::all_of(sels_, [](const Selection& s) { return s.empty(); });
    if (all_empty) {
        // Без выделения копируется строка целиком (с переводом строки).
        info.whole_lines = true;
        for (const std::size_t line : touched_lines()) {
            std::string part = t.substr(t.line_start(line), t.line_end(line) - t.line_start(line)) + "\n";
            info.text += part;
            info.parts.push_back(std::move(part));
        }
    } else {
        for (const Selection& s : sels_) {
            if (s.empty()) continue;
            if (!info.parts.empty()) info.text += '\n';
            info.parts.push_back(t.substr(s.start(), s.length()));
            info.text += info.parts.back();
        }
    }
    clipboard_->set_text(info.text);
    last_copy_ = std::move(info);
    if (!cut) return;
    if (last_copy_.whole_lines) {
        delete_lines();
        return;
    }
    const std::string_view empty;
    if (snippet_edit(SnippetEdit::Insert, std::span(&empty, 1))) return;
    std::vector<TextReplacement> plan;
    for (const Selection& s : sels_)
        if (!s.empty()) plan.push_back({{s.start(), s.end()}, {}});
    const ScopedFlag own(own_edit_);
    commit(apply_replacements(*doc_, sels_, plan));
}

void EditorController::paste() {
    const std::string text = clipboard_->text();
    if (text.empty()) return;
    const ScopedFlag own(own_edit_);
    const TextSnapshot& t = doc_->text();
    const bool ours = text == last_copy_.text;
    const bool all_empty = std::ranges::all_of(sels_, [](const Selection& s) { return s.empty(); });

    if (ours && last_copy_.whole_lines && all_empty) {
        // Скопированные целиком строки вставляются над строкой курсора, а не в его позицию.
        const bool spread = last_copy_.parts.size() == sels_.size();
        std::vector<TextReplacement> plan;
        for (std::size_t i = 0; i < sels_.size(); ++i) {
            const std::size_t at = t.line_start(t.line_of_offset(sels_[i].head));
            if (!plan.empty() && plan.back().range.start == at) continue;  // два курсора в строке
            plan.push_back({{at, at}, spread ? last_copy_.parts[i] : last_copy_.text});
        }
        commit(apply_replacements(*doc_, sels_, plan));
        return;
    }

    // Мультикурсорная вставка: по части на курсор, если количества совпадают.
    std::vector<std::string_view> parts;
    if (ours && last_copy_.parts.size() == sels_.size() && sels_.size() > 1) {
        parts.assign(last_copy_.parts.begin(), last_copy_.parts.end());
    } else if (sels_.size() > 1) {
        if (auto lines = split_lines(text); lines.size() == sels_.size()) parts = std::move(lines);
    }
    if (!parts.empty()) {
        if (snippet_edit(SnippetEdit::Insert, parts)) return;
        commit(editing::insert_texts(*doc_, sels_, parts, kNoUndoGroup));
    } else {
        const std::string_view view(text);
        if (snippet_edit(SnippetEdit::Insert, std::span(&view, 1))) return;
        commit(editing::insert_text(*doc_, sels_, text, kNoUndoGroup));
    }
}

bool EditorController::execute(EditorCommand cmd) {
    using C = EditorCommand;
    const float lh = measurer_->line_height();
    const bool column = cmd == C::ColumnSelectLeft || cmd == C::ColumnSelectRight ||
                        cmd == C::ColumnSelectUp || cmd == C::ColumnSelectDown;
    if (!column && cmd != C::Copy && cmd != C::ScrollLineUp && cmd != C::ScrollLineDown)
        keyboard_column_.reset();
    const int page = std::max(1, static_cast<int>(view_h_ / lh) - 1);
    switch (cmd) {
        case C::ColumnSelectLeft: case C::ColumnSelectRight:
        case C::ColumnSelectUp: case C::ColumnSelectDown:
            extend_column(cmd);
            return true;
        case C::CursorLeft: case C::CursorRight: case C::CursorWordLeft: case C::CursorWordRight:
        case C::CursorHome: case C::CursorEnd: case C::CursorDocumentStart: case C::CursorDocumentEnd:
            apply_motion(cmd, false);
            return true;
        case C::SelectLeft: case C::SelectRight: case C::SelectWordLeft: case C::SelectWordRight:
        case C::SelectHome: case C::SelectEnd: case C::SelectDocumentStart: case C::SelectDocumentEnd:
            apply_motion(cmd, true);
            return true;
        case C::CursorUp: move_vertical(-1, false); return true;
        case C::CursorDown: move_vertical(1, false); return true;
        case C::SelectUp: move_vertical(-1, true); return true;
        case C::SelectDown: move_vertical(1, true); return true;
        // Страница: вид и курсор сдвигаются вместе — курсор остаётся на той же строке
        // экрана; прокрутка вмешивается, только если курсор ушёл за край.
        case C::CursorPageUp: case C::SelectPageUp:
            scroll_by(0, -static_cast<float>(page) * lh);
            move_vertical(-page, cmd == C::SelectPageUp, 0.0F);
            return true;
        case C::CursorPageDown: case C::SelectPageDown:
            scroll_by(0, static_cast<float>(page) * lh);
            move_vertical(page, cmd == C::SelectPageDown, 0.0F);
            return true;
        case C::ToggleWordWrap: {
            EditorOptions o = options_;
            o.word_wrap = !o.word_wrap;
            set_options(o);
            return true;
        }
        case C::ToggleWhitespace: {
            EditorOptions o = options_;
            o.draw_white_space = o.draw_white_space == WhitespaceMode::None
                                    ? WhitespaceMode::All : WhitespaceMode::None;
            set_options(o);
            return true;
        }
        case C::ScrollLineUp: scroll_by(0, -lh); return true;
        case C::ScrollLineDown: scroll_by(0, lh); return true;

        case C::SelectAll: set_selections(editing::select_all(doc_->text())); return true;
        case C::ExpandToLine: set_selections(editing::expand_to_lines(doc_->text(), sels_)); reveal_primary(); return true;
        case C::SplitIntoLines: set_selections(editing::split_into_lines(doc_->text(), sels_)); return true;
        case C::AddNextOccurrence: {
            const bool from_caret = sels_.primary().empty();
            const SelectionSet next = editing::add_next_occurrence(
                doc_->text(), sels_, {.case_sensitive = true, .whole_word = occurrence_whole_word_});
            sels_ = next;
            // Как в Sublime: начали со слова под курсором — дальше ищем только целые слова.
            if (from_caret) occurrence_whole_word_ = true;
            reveal_primary();
            touch();
            return true;
        }
        case C::AddCursorAbove: add_cursor_vertical(-1); return true;
        case C::AddCursorBelow: add_cursor_vertical(1); return true;
        case C::CollapseSelections: {
            if (sels_.size() > 1) {
                sels_.collapse_to_primary();
            } else if (!sels_.primary().empty()) {
                auto caret = sels_.primary();
                caret.anchor = caret.head;
                caret.goal = Selection::kNoGoal;
                sels_ = SelectionSet(caret);
            } else {
                return false;  // нечего сворачивать — Esc может обработать кто-то ещё
            }
            occurrence_whole_word_ = false;
            touch();
            return true;
        }
        case C::DeleteBackward: {
            if (snippet_edit(SnippetEdit::Backspace)) return true;
            const ScopedFlag own(own_edit_);
            const int width = options_.smart_backspace ? std::max(1, options_.indent.width) : 0;
#if B3ED_WITH_TOOLS
            return commit(editing::delete_backward(*doc_, sels_, width, options_.auto_match_enabled));
#else
            return commit(editing::delete_backward(*doc_, sels_, width));
#endif
        }
        case C::DeleteForward: { if (snippet_edit(SnippetEdit::Delete)) return true; const ScopedFlag own(own_edit_); return commit(editing::delete_forward(*doc_, sels_)); }
        case C::DeleteWordBackward: { if (snippet_edit(SnippetEdit::WordBackspace)) return true; const ScopedFlag own(own_edit_); return commit(editing::delete_word_backward(*doc_, sels_)); }
        case C::DeleteWordForward: { if (snippet_edit(SnippetEdit::WordDelete)) return true; const ScopedFlag own(own_edit_); return commit(editing::delete_word_forward(*doc_, sels_)); }
        case C::SnippetNext: return snippet_move(false);
        case C::SnippetPrevious: return snippet_move(true);
        case C::SnippetNextChoice: return snippet_choose(false);
        case C::SnippetPreviousChoice: return snippet_choose(true);
        case C::SnippetCancel: { const bool active = snippet_.active(); snippet_.cancel(); touch(); return active; }
        case C::DeleteLine: delete_lines(); return true;
#if B3ED_WITH_TOOLS
        case C::ToggleLineComment: return toggle_comment();
        case C::ToggleMarkdownTask: toggle_markdown_task(); return true;
#endif
        case C::DuplicateLine: duplicate_lines(); return true;
        case C::Newline: newline(); return true;
        case C::Indent: indent(); return true;
        case C::Outdent: outdent(); return true;
        case C::Undo: case C::Redo: {
            const ScopedFlag own(own_edit_);
            const bool done = cmd == C::Undo ? editing::undo(*doc_, sels_) : editing::redo(*doc_, sels_);
            if (done) after_edit();
            return done;
        }
        case C::Copy: copy(false); return true;
        case C::Cut: copy(true); return true;
        case C::Paste: paste(); return true;
    }
    return false;
}

void EditorController::extend_column(EditorCommand cmd) {
    using C = EditorCommand;
    drag_.reset();
    if (!keyboard_column_) {
        const Selection& primary = sels_.primary();
        const float x = visual_x(primary);
        keyboard_column_ = KeyboardColumn{primary, primary, x, x};
    }
    auto& box = *keyboard_column_;
    // Перед шагом вверх уточняем высоту предыдущей строки: оценка переноса
    // по числу ячеек может отличаться от разбиения по словам.
    if (cmd == C::ColumnSelectUp && wrap_.enabled()) {
        const auto line = doc_->text().line_of_offset(box.head.head);
        if (line > 0) line_wrap(line - 1);
    }
    auto row = visual_row(box.head);
    if (cmd == C::ColumnSelectUp && row > 0) --row;
    if (cmd == C::ColumnSelectDown && row + 1 < wrap_.total_rows()) ++row;
    if (cmd == C::ColumnSelectLeft) box.head_x = std::max(0.0F, box.head_x - measurer_->cell_width());
    if (cmd == C::ColumnSelectRight) box.head_x += measurer_->cell_width();

    box.head = caret_at_row(row, box.head_x, true);
    sels_ = column_selection(visual_row(box.anchor), box.anchor_x, row, box.head_x, true);
    occurrence_whole_word_ = false;
    reveal_primary();
    touch();
}

// ------------------------------------------------------------------ мышь

std::size_t EditorController::row_at(float y) const {
    const float doc_y = std::max(0.0F, y + scroll_y_);
    return std::min(static_cast<std::size_t>(doc_y / measurer_->line_height()), wrap_.total_rows() - 1);
}

SelectionSet EditorController::column_selection(std::size_t row_a, float x_a, std::size_t row_b, float x_b,
                                                bool include_end) {
    const std::size_t lo = std::min(row_a, row_b);
    const std::size_t hi = std::max(row_a, row_b);
    std::vector<Selection> v;
    v.reserve(hi - lo + 1);
    std::size_t primary = 0;
    for (std::size_t row = lo; row <= hi; ++row) {
        // Ряд короче левого края прямоугольника даёт пустую каретку в своём конце
        // (как в VS Code): набор текста в колонку получает курсор в каждом ряду.
        auto selection = caret_at_row(row, x_b, include_end);
        selection.anchor = caret_at_row(row, x_a, include_end).head;
        selection.goal = goal_from_x(x_b);
        if (row == row_b) primary = v.size();
        v.push_back(selection);
    }
    return SelectionSet(std::move(v), primary);
}

void EditorController::mouse_down(float x, float y, int clicks, platform::Modifiers mods) {
    const TextSnapshot& t = doc_->text();
    keyboard_column_.reset();
    const std::size_t off = offset_at(x, y);
    occurrence_whole_word_ = false;

    // Alt+Shift проверяется раньше Shift: более специфичное сочетание — первым.
    if ((mods & platform::kModAlt) != 0 && (mods & platform::kModShift) != 0) {
        // Колоночное выделение: угол прямоугольника — в координатах документа (с прокруткой).
        const std::size_t row = row_at(y);
        const float doc_x = std::max(0.0F, x + scroll_x_);
        drag_ = Drag{DragMode::Column, {off, off}, false, {}, row, doc_x};
        sels_ = column_selection(row, doc_x, row, doc_x);
        touch();
        return;
    }

    if ((mods & platform::kModShift) != 0 && clicks == 1) {
        // Shift+клик расширяет основное выделение.
        std::vector<Selection> v(sels_.begin(), sels_.end());
        Selection& p = v[sels_.primary_index()];
        p = Selection::range(p.anchor, off);
        const std::size_t anchor = p.anchor;
        sels_ = SelectionSet(std::move(v), sels_.primary_index());
        drag_ = Drag{DragMode::Char, {anchor, anchor}, false, {}};
        touch();
        return;
    }

    DragMode mode = DragMode::Char;
    if (clicks == 2) mode = DragMode::Word;
    if (clicks >= 3) mode = DragMode::Line;
    TextRange range{off, off};
    if (mode == DragMode::Word) range = word_at(t, off);
    if (mode == DragMode::Line) {
        const std::size_t line = t.line_of_offset(off);
        range = {t.line_start(line), t.line_start(line + 1)};
    }
    const bool add = (mods & platform::kModCtrl) != 0;
    drag_ = Drag{mode, range, add, sels_};
    const Selection sel = Selection::range(range.start, range.end);
    if (add) {
        sels_.add(sel);
    } else {
        sels_ = SelectionSet(sel);
    }
    touch();
}

void EditorController::mouse_drag(float x, float y) { drag_to(x, y, std::nullopt); }

bool EditorController::drag_autoscroll(float x, float y, float dt_seconds) {
    if (!drag_) return false;
    // Скорость: базовые 2 строки в секунду + 10 px/с на каждый пиксель за краем (как в VS Code).
    const auto speed = [&](float outside) {
        return std::copysign((2 * measurer_->line_height()) + (std::abs(outside) * 10.0F), outside) * dt_seconds;
    };
    float dx = 0;
    float dy = 0;
    if (y < 0) dy = speed(y);
    if (y > view_h_) dy = speed(y - view_h_);
    if (x < 0) dx = speed(x);
    if (x > view_w_) dx = speed(x - view_w_);
    if (dx == 0 && dy == 0) return false;
    scroll_by(dx, dy);
    // Голова выделения — у края, а не за ним; поле не нужно: прокруткой правит таймер.
    drag_to(std::clamp(x, 0.0F, view_w_), std::clamp(y, 0.0F, std::max(0.0F, view_h_ - 1)), 0.0F);
    return true;
}

void EditorController::drag_to(float x, float y, std::optional<float> reveal_margin) {
    if (!drag_) return;
    const Drag& drag = *drag_;  // drag_ не меняется до конца функции
    if (drag.mode == DragMode::Column) {
        sels_ = column_selection(drag.column_row, drag.column_x, row_at(y), std::max(0.0F, x + scroll_x_));
        reveal_primary(reveal_margin);
        touch();
        return;
    }
    const TextSnapshot& t = doc_->text();
    const std::size_t off = offset_at(x, y);
    TextRange cur{off, off};
    if (drag.mode == DragMode::Word) {
        cur = word_at(t, off);
    } else if (drag.mode == DragMode::Line) {
        const std::size_t line = t.line_of_offset(off);
        cur = {t.line_start(line), t.line_start(line + 1)};
    }
    const TextRange& a = drag.anchor;
    // Объединение исходного слова/строки и текущего; направление — к мыши.
    const Selection sel = cur.start < a.start ? Selection::range(a.end, cur.start)
                                              : Selection::range(a.start, std::max(a.end, cur.end));
    if (drag.add) {
        SelectionSet s = drag.base;
        s.add(sel);
        sels_ = std::move(s);
    } else {
        std::vector<Selection> v(sels_.begin(), sels_.end());
        v[sels_.primary_index()] = sel;
        sels_ = SelectionSet(std::move(v), sels_.primary_index());
    }
    reveal_primary(reveal_margin);
    touch();
}

void EditorController::mouse_up() { drag_.reset(); }

}  // namespace b3ed::ui
