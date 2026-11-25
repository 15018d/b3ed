// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Правки по метаданным языка: XML-теги и переключение комментариев одной транзакцией.
#include "core/comments.hpp"
#include "ui/editor_controller.hpp"

namespace b3ed::ui {
bool EditorController::type_xml_greater() {
    const auto& text = doc_->text();
    std::vector<std::string> replacements;
    std::vector<TextEdit> edits;
    std::vector<Selection> after;
    replacements.reserve(sels_.size());
    edits.reserve(sels_.size());
    after.reserve(sels_.size());
    std::size_t removed = 0;
    std::size_t inserted = 0;
    bool handled = false;
    for (std::size_t i = 0; i < sels_.size(); ++i) {
        const auto& selection = sels_[i];
        const bool align =
            options_.auto_indent && options_.smart_indent && single_selection_on_line(i);
        const auto plan = selection.empty() ? xml_edit_.greater(text, selection.head,
                                                                options_.auto_match_enabled, align)
                                            : std::nullopt;
        const auto start = plan ? plan->start : selection.start();
        replacements.push_back(plan ? plan->text : ">");
        const auto caret = plan ? plan->caret : 1;
        edits.push_back({start, selection.end() - start, replacements.back()});
        after.push_back(Selection::caret(start - removed + inserted + caret));
        removed += selection.end() - start;
        inserted += replacements.back().size();
        handled = handled || plan.has_value();
    }
    if (!handled) return false;
    SelectionSet selections(std::move(after), sels_.primary_index());
    const ScopedFlag own(own_edit_);
    // Автоматический суффикс и ввод '>' отменяются вместе, отдельно от прежнего ввода.
    const auto status =
        doc_->apply(edits, {.selections_before = sels_, .selections_after = selections});
    if (status) sels_ = std::move(selections);
    commit(status);
    return true;
}
bool EditorController::toggle_comment() {
    const ScopedFlag own(own_edit_);
    if (!options_.line_comment.empty()) {
        const auto lines = touched_lines();
        return commit(apply_replacements(
            *doc_, sels_, plan_toggle_line_comments(doc_->text(), lines, options_.line_comment)));
    }
    std::vector<TextRange> ranges;
    ranges.reserve(sels_.size());
    for (const auto& selection : sels_) {
        if (!selection.empty()) {
            ranges.push_back({selection.start(), selection.end()});
        } else {
            const auto line = doc_->text().line_of_offset(selection.head);
            ranges.push_back(
                {leading_whitespace(doc_->text(), line).end, doc_->text().line_end(line)});
        }
    }
    const auto plan = plan_toggle_block_comments(doc_->text(), ranges, options_.block_comment);
    if (!plan) return commit(plan.error());
    if (options_.indent_syntax == IndentSyntax::Xml) {
        xml_edit_.begin_input();
        for (const auto& edit : *plan)
            if (!edit.text.empty() && !xml_edit_.can_comment(doc_->text(), edit.range.start))
                return commit(Error{0, "XML comments require a complete text or element range"});
    }
    return commit(apply_replacements(*doc_, sels_, *plan));
}
}  // namespace b3ed::ui
