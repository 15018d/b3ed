// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Команды редактора. У каждой — стабильное строковое имя ("editor.cursor_left"):
// на него ссылаются кеймапы, палитра команд и (в будущем) плагины.
// Перечисление и имена генерируются из одного списка и не могут разойтись.

#include <cstdint>
#include <optional>
#include <string_view>

namespace b3ed::ui {

#define B3ED_EDITOR_COMMANDS(X)                         \
    X(CursorLeft, "editor.cursor_left")                 \
    X(CursorRight, "editor.cursor_right")               \
    X(CursorUp, "editor.cursor_up")                     \
    X(CursorDown, "editor.cursor_down")                 \
    X(CursorWordLeft, "editor.cursor_word_left")        \
    X(CursorWordRight, "editor.cursor_word_right")      \
    X(CursorHome, "editor.cursor_home")                 \
    X(CursorEnd, "editor.cursor_end")                   \
    X(CursorPageUp, "editor.cursor_page_up")            \
    X(CursorPageDown, "editor.cursor_page_down")        \
    X(CursorDocumentStart, "editor.cursor_document_start") \
    X(CursorDocumentEnd, "editor.cursor_document_end")  \
    X(SelectLeft, "editor.select_left")                 \
    X(SelectRight, "editor.select_right")               \
    X(SelectUp, "editor.select_up")                     \
    X(SelectDown, "editor.select_down")                 \
    X(SelectWordLeft, "editor.select_word_left")        \
    X(SelectWordRight, "editor.select_word_right")      \
    X(SelectHome, "editor.select_home")                 \
    X(SelectEnd, "editor.select_end")                   \
    X(SelectPageUp, "editor.select_page_up")            \
    X(SelectPageDown, "editor.select_page_down")        \
    X(SelectDocumentStart, "editor.select_document_start") \
    X(SelectDocumentEnd, "editor.select_document_end")  \
    X(SelectAll, "editor.select_all")                   \
    X(ExpandToLine, "editor.expand_to_line")            \
    X(SplitIntoLines, "editor.split_into_lines")        \
    X(AddNextOccurrence, "editor.add_next_occurrence")  \
    X(AddCursorAbove, "editor.add_cursor_above")        \
    X(AddCursorBelow, "editor.add_cursor_below")        \
    X(CollapseSelections, "editor.collapse_selections") \
    X(DeleteBackward, "editor.delete_backward")         \
    X(DeleteForward, "editor.delete_forward")           \
    X(DeleteWordBackward, "editor.delete_word_backward") \
    X(DeleteWordForward, "editor.delete_word_forward")  \
    X(DeleteLine, "editor.delete_line")                 \
    X(DuplicateLine, "editor.duplicate_line")           \
    X(Newline, "editor.newline")                        \
    X(Indent, "editor.indent")                          \
    X(Outdent, "editor.outdent")                        \
    X(Undo, "editor.undo")                              \
    X(Redo, "editor.redo")                              \
    X(Copy, "editor.copy")                              \
    X(Cut, "editor.cut")                                \
    X(Paste, "editor.paste")                            \
    X(ToggleWordWrap, "editor.toggle_word_wrap")        \
    X(ScrollLineUp, "editor.scroll_line_up")            \
    X(ScrollLineDown, "editor.scroll_line_down")

enum class EditorCommand : std::uint8_t {
#define B3ED_ENUM(id, name) id,
    B3ED_EDITOR_COMMANDS(B3ED_ENUM)
#undef B3ED_ENUM
};

std::string_view command_name(EditorCommand c) noexcept;
std::optional<EditorCommand> editor_command_from_name(std::string_view name) noexcept;

}  // namespace b3ed::ui
