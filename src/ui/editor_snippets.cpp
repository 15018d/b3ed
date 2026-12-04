// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/text_nav.hpp"
#include "ui/editor_controller.hpp"

namespace b3ed::ui {
void EditorController::touch() noexcept {
    if (!own_edit_ && snippet_.active() && !snippet_.valid_for(sels_)) snippet_.cancel();
    ++revision_;
}
Result<ExpandedSnippet> EditorController::prepare_snippet(std::string_view source,
                                                          const Selection& selection,
                                                          std::size_t cursor_index) const {
    auto variables = snippet_variables_ ? snippet_variables_() : SnippetVariables{};
    const auto& text = doc_->text();
    const auto line = text.line_of_offset(selection.head);
    const auto word = word_at(text, selection.head);
    const auto ws = leading_whitespace_to(text, selection.start());
    if (selection.length() > kMaxSnippetBytes ||
        text.line_end(line) - text.line_start(line) > kMaxSnippetBytes ||
        word.length() > kMaxSnippetBytes || ws.length() > 4096)
        return Error{0, "Snippet context is too large"};
    variables["TM_SELECTED_TEXT"] = text.substr(selection.start(), selection.length());
    variables["TM_CURRENT_LINE"] = text.line(line);
    variables["TM_CURRENT_WORD"] = text.substr(word.start, word.length());
    variables["TM_LINE_INDEX"] = std::to_string(line);
    variables["TM_LINE_NUMBER"] = std::to_string(line + 1);
    variables["CURSOR_INDEX"] = std::to_string(cursor_index);
    variables["CURSOR_NUMBER"] = std::to_string(cursor_index + 1);
#if B3ED_WITH_TOOLS
    variables["LINE_COMMENT"] = options_.line_comment;
#endif
    // Clipboard читается только если переменная действительно запрошена.
    if (source.find("CLIPBOARD") != std::string_view::npos)
        variables["CLIPBOARD"] = clipboard_->text();
    return expand_snippet_text(
        source, variables,
        {.line_indent = text.substr(ws.start, ws.length()), .indent = options_.indent});
}
void EditorController::begin_snippet(std::vector<PlacedSnippet> snippets, std::size_t primary) {
    snippet_.start(*doc_, sels_, std::move(snippets), primary);
    align_selections();
    reveal_primary();
    touch();
}
Status EditorController::insert_snippet(std::string_view source) {
    if (doc_->read_only()) return Error{0, "the document is read-only"};
    if (sels_.size() > 64) return Error{0, "At most 64 snippet insertions are supported"};
    align_selections();
    std::vector<PlacedSnippet> snippets;
    std::vector<Selection> after;
    snippets.reserve(sels_.size());
    after.reserve(sels_.size());
    std::size_t removed = 0;
    std::size_t inserted = 0;
    std::size_t fields = 0;
    for (std::size_t i = 0; i < sels_.size(); ++i) {
        auto expanded = prepare_snippet(source, sels_[i], i);
        if (!expanded) return expanded.error();
        const auto start = sels_[i].start() - removed + inserted;
        after.push_back(snippet_initial_selection(*expanded, start));
        removed += sels_[i].length();
        inserted += expanded->text.size();
        fields += expanded->fields.size();
        if (inserted > kMaxSnippetBytes || fields > kMaxSnippetFields)
            return Error{0, "Snippet batch exceeds its limits"};
        snippets.push_back({std::move(*expanded), start});
    }
    std::vector<TextEdit> edits;
    edits.reserve(sels_.size());
    for (std::size_t i = 0; i < sels_.size(); ++i)
        edits.push_back({sels_[i].start(), sels_[i].length(), snippets[i].snippet.text});
    const auto primary = sels_.primary_index();
    SelectionSet next(std::move(after), primary);
    const ScopedFlag own(own_edit_);
    auto status = doc_->apply(edits, {.selections_before = sels_, .selections_after = next});
    if (!status) return status;
    sels_ = std::move(next);
    begin_snippet(std::move(snippets), primary);
    commit(status);
    return {};
}
bool EditorController::snippet_edit(SnippetEdit action, std::span<const std::string_view> texts) {
    if (!snippet_.active()) return false;
    if (doc_->read_only()) {
        commit(Error{0, "the document is read-only"});
        return true;
    }
    align_selections();
    const ScopedFlag own(own_edit_);
    const auto status = snippet_.edit(*doc_, sels_, action, texts);
    if (!status) return false;
    preedit_.clear();
    preedit_cursor_ = 0;
    commit(*status);
    return true;
}
bool EditorController::snippet_move(bool previous) {
    if (!snippet_active()) {
        snippet_.cancel();
        return false;
    }
    const ScopedFlag own(own_edit_);
    commit(snippet_.move(*doc_, sels_, previous));
    return true;
}
bool EditorController::snippet_choose(bool previous) {
    if (!snippet_choices()) return false;
    const ScopedFlag own(own_edit_);
    commit(snippet_.choose(*doc_, sels_, previous));
    return true;
}
}  // namespace b3ed::ui
