// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Команды уровня приложения (не конкретного редактора): имена и заголовки.
// Обработчики регистрирует приложение; список здесь — чтобы кеймап по умолчанию и
// палитру можно было проверить тестами без запуска GUI.

#define B3ED_APP_COMMANDS(X)                                                    \
    X(Save, "app.save", "Save")                                                 \
    X(Quit, "app.quit", "Quit")                                                 \
    X(ZoomIn, "app.zoom_in", "Zoom In")                                         \
    X(ZoomOut, "app.zoom_out", "Zoom Out")                                      \
    X(ZoomReset, "app.zoom_reset", "Reset Zoom")                                \
    X(ReloadConfig, "app.reload_config", "Reload Settings and Key Bindings")    \
    X(ToggleAutoSave, "app.toggle_auto_save", "Toggle Auto Save")               \
    X(NewFile, "app.new_file", "New File")                                      \
    X(CloseFile, "app.close_file", "Close File")                                \
    X(CloseAll, "app.close_all", "Close All Files")                             \
    X(SaveAll, "app.save_all", "Save All")                                      \
    X(NextFile, "app.next_file", "Next Tab")                                    \
    X(PreviousFile, "app.previous_file", "Previous Tab")                        \
    X(SelectFile, "app.select_file", "Go to Tab")                               \
    X(ReopenClosed, "app.reopen_closed_file", "Reopen Closed File")             \
    X(CommandPalette, "app.command_palette", "Show Command Palette")            \
    X(PaletteNext, "palette.select_next", "Palette: Select Next")               \
    X(PalettePrevious, "palette.select_previous", "Palette: Select Previous")   \
    X(PalettePageDown, "palette.page_down", "Palette: Page Down")               \
    X(PalettePageUp, "palette.page_up", "Palette: Page Up")                     \
    X(PaletteAccept, "palette.accept", "Palette: Run Selected Command")         \
    X(PaletteCancel, "palette.cancel", "Palette: Close")
