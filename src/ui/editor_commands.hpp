// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Команды редактора. У каждой — стабильное строковое имя ("editor.cursor_left"):
// на него ссылаются кеймапы, палитра команд и (в будущем) плагины.
// Перечисление, имена и заголовки (для палитры) генерируются из одного списка.

#include <cstdint>
#include <optional>
#include <functional>
#include <string_view>

#include "commands/command_registry.hpp"

namespace b3ed::ui {

#define B3ED_EDITOR_COMMANDS(X)                         \
    X(CursorLeft, "editor.cursor_left", "Cursor Left")                 \
    X(CursorRight, "editor.cursor_right", "Cursor Right")               \
    X(CursorUp, "editor.cursor_up", "Cursor Up")                     \
    X(CursorDown, "editor.cursor_down", "Cursor Down")                 \
    X(CursorWordLeft, "editor.cursor_word_left", "Cursor Word Left")        \
    X(CursorWordRight, "editor.cursor_word_right", "Cursor Word Right")      \
    X(CursorHome, "editor.cursor_home", "Cursor to Line Start")                 \
    X(CursorEnd, "editor.cursor_end", "Cursor to Line End")                   \
    X(CursorPageUp, "editor.cursor_page_up", "Page Up")            \
    X(CursorPageDown, "editor.cursor_page_down", "Page Down")        \
    X(CursorDocumentStart, "editor.cursor_document_start", "Cursor to Document Start") \
    X(CursorDocumentEnd, "editor.cursor_document_end", "Cursor to Document End")  \
    X(SelectLeft, "editor.select_left", "Select Left")                 \
    X(SelectRight, "editor.select_right", "Select Right")               \
    X(SelectUp, "editor.select_up", "Select Up")                     \
    X(SelectDown, "editor.select_down", "Select Down")                 \
    X(SelectWordLeft, "editor.select_word_left", "Select Word Left")        \
    X(SelectWordRight, "editor.select_word_right", "Select Word Right")      \
    X(SelectHome, "editor.select_home", "Select to Line Start")                 \
    X(SelectEnd, "editor.select_end", "Select to Line End")                   \
    X(SelectPageUp, "editor.select_page_up", "Select Page Up")            \
    X(SelectPageDown, "editor.select_page_down", "Select Page Down")        \
    X(SelectDocumentStart, "editor.select_document_start", "Select to Document Start") \
    X(SelectDocumentEnd, "editor.select_document_end", "Select to Document End")  \
    X(SelectAll, "editor.select_all", "Select All")                   \
    X(ExpandToLine, "editor.expand_to_line", "Expand Selection to Line")            \
    X(SplitIntoLines, "editor.split_into_lines", "Split Selection into Lines")        \
    X(AddNextOccurrence, "editor.add_next_occurrence", "Add Next Occurrence")  \
    X(ColumnSelectUp, "editor.column_select_up", "Column Select Up") \
    X(ColumnSelectDown, "editor.column_select_down", "Column Select Down") \
    X(ColumnSelectLeft, "editor.column_select_left", "Column Select Left") \
    X(ColumnSelectRight, "editor.column_select_right", "Column Select Right") \
    X(AddCursorAbove, "editor.add_cursor_above", "Add Cursor Above")        \
    X(AddCursorBelow, "editor.add_cursor_below", "Add Cursor Below")        \
    X(CollapseSelections, "editor.collapse_selections", "Single Selection") \
    X(DeleteBackward, "editor.delete_backward", "Delete Left")         \
    X(DeleteForward, "editor.delete_forward", "Delete Right")           \
    X(DeleteWordBackward, "editor.delete_word_backward", "Delete Word Left") \
    X(DeleteWordForward, "editor.delete_word_forward", "Delete Word Right")  \
    X(DeleteLine, "editor.delete_line", "Delete Line")                 \
    X(ToggleLineComment, "editor.toggle_line_comment", "Toggle Comment") \
    X(DuplicateLine, "editor.duplicate_line", "Duplicate Line")           \
    X(ToggleMarkdownTask, "editor.toggle_markdown_task", "Toggle Markdown Task") \
    X(Newline, "editor.newline", "Insert Line Break")                        \
    X(Indent, "editor.indent", "Indent")                          \
    X(Outdent, "editor.outdent", "Outdent")                        \
    X(Undo, "editor.undo", "Undo")                              \
    X(Redo, "editor.redo", "Redo")                              \
    X(Copy, "editor.copy", "Copy")                              \
    X(Cut, "editor.cut", "Cut")                                \
    X(Paste, "editor.paste", "Paste")                            \
    X(SnippetNext, "editor.snippet_next", "Next Snippet Field")            \
    X(SnippetPrevious, "editor.snippet_previous", "Previous Snippet Field") \
    X(SnippetCancel, "editor.snippet_cancel", "Exit Snippet")               \
    X(SnippetNextChoice, "editor.snippet_next_choice", "Next Snippet Choice") \
    X(SnippetPreviousChoice, "editor.snippet_previous_choice", "Previous Snippet Choice") \
    X(ToggleWordWrap, "editor.toggle_word_wrap", "Toggle Word Wrap")        \
    X(ToggleWhitespace, "editor.toggle_whitespace", "Toggle Whitespace")   \
    X(ScrollLineUp, "editor.scroll_line_up", "Scroll Line Up")            \
    X(ScrollLineDown, "editor.scroll_line_down", "Scroll Line Down")

enum class EditorCommand : std::uint8_t {
#define B3ED_ENUM(id, name, title) id,
    B3ED_EDITOR_COMMANDS(B3ED_ENUM)
#undef B3ED_ENUM
};

std::string_view command_name(EditorCommand c) noexcept;
std::string_view command_title(EditorCommand c) noexcept;  // для палитры команд
std::optional<EditorCommand> editor_command_from_name(std::string_view name) noexcept;

class EditorController;

// Зарегистрировать команды редактора в реестре. Обработчик выполняется на активном
// редакторе — его возвращает active (nullptr — «нет редактора», команда не выполняется).
// Так привязки клавиш не зависят от того, сколько редакторов открыто и какой в фокусе.
// Кроме команд из списка — команды с аргументами:
//   editor.insert {"text": "..."} — вставить текст в позиции курсоров.
Status register_editor_commands(commands::CommandRegistry& registry, const std::function<EditorController*()>& active,
                                const std::function<EditorController*()>& source = {});

}  // namespace b3ed::ui
