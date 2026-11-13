// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Операции редактирования с мультикурсорами: движение, выделение, ввод, удаление.
//
// Функции не знают об UI. Движение — чистые функции (текст, выделения) → выделения.
// Правки меняют Document и SelectionSet вместе; каждая операция — одна атомарная
// правка документа (один шаг undo), выделения записываются в историю.
//
// Вертикальное движение (вверх/вниз, PageUp) зависит от визуальных колонок, переносов
// и шрифта — оно реализуется в слое отображения поверх Selection::goal.

#include <span>
#include <string_view>

#include "core/document.hpp"
#include "core/search.hpp"
#include "core/selection.hpp"

namespace b3ed::editing {

// Ключи группировки undo для стандартных операций.
inline constexpr UndoGroup kTypingGroup = 1;
inline constexpr UndoGroup kDeleteBackwardGroup = 2;
inline constexpr UndoGroup kDeleteForwardGroup = 3;

enum class Motion {
    CharLeft,
    CharRight,
    WordLeft,
    WordRight,
    LineStart,
    SmartHome,  // к отступу / к началу строки
    LineEnd,
    DocumentStart,
    DocumentEnd,
};

// Сдвинуть все курсоры. extend — расширять выделение (Shift), иначе схлопнуть в каретку.
// Без extend CharLeft/CharRight на непустом выделении ставят каретку на его край.
SelectionSet move(const TextSnapshot& text, const SelectionSet& sels, Motion motion, bool extend);

// ---- выделение
SelectionSet select_all(const TextSnapshot& text);
// Ctrl+L: каждое выделение — до целых строк (с переводом строки); повтор добавляет строку.
SelectionSet expand_to_lines(const TextSnapshot& text, const SelectionSet& sels);
// Пустые выделения — до слова под курсором; непустые не меняются.
SelectionSet expand_to_words(const TextSnapshot& text, const SelectionSet& sels);
// Ctrl+Shift+L: многострочные выделения — по выделению на строку.
SelectionSet split_into_lines(const TextSnapshot& text, const SelectionSet& sels);
// Ctrl+D: если основное выделение пустое — выделить слова под курсорами; иначе добавить
// следующее вхождение текста основного выделения (с переходом через конец документа).
SelectionSet add_next_occurrence(const TextSnapshot& text, const SelectionSet& sels,
                                 const SearchOptions& options = {});

// ---- правки (меняют doc и sels; при ошибке оба остаются прежними)

// Заменить каждое выделение на text (ввод с клавиатуры, вставка из буфера).
// group: kTypingGroup для набора, kNoUndoGroup для вставки.
Status insert_text(Document& doc, SelectionSet& sels, std::string_view text,
                   UndoGroup group = kTypingGroup);
// Свой текст для каждого выделения (мультикурсорная вставка: строка буфера на курсор).
// texts.size() должен совпадать с sels.size().
Status insert_texts(Document& doc, SelectionSet& sels, std::span<const std::string_view> texts,
                    UndoGroup group = kNoUndoGroup);

// Backspace: indent_width > 0 удаляет ведущий отступ до предыдущей позиции;
// вне отступа — одну графему, непустое выделение удаляется целиком.
// delete_pairs — удалить обе скобки пустой автоматически вставленной пары.
Status delete_backward(Document& doc, SelectionSet& sels, int indent_width = 0, bool delete_pairs = false);
Status delete_forward(Document& doc, SelectionSet& sels);        // Delete
Status delete_word_backward(Document& doc, SelectionSet& sels);  // Ctrl+Backspace
Status delete_word_forward(Document& doc, SelectionSet& sels);   // Ctrl+Delete

// Undo/redo с восстановлением выделений из истории (или переносом через изменения,
// если в записи их нет). Возвращают false, если отменять/повторять нечего.
bool undo(Document& doc, SelectionSet& sels);
bool redo(Document& doc, SelectionSet& sels);

}  // namespace b3ed::editing
