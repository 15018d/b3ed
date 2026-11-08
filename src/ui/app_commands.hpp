// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Команды уровня приложения (не конкретного редактора): имена и заголовки.
// Обработчики регистрирует приложение; список здесь — чтобы кеймап по умолчанию и
// палитру можно было проверить тестами без запуска GUI.

#define B3ED_APP_COMMANDS(X)                                  \
    X(Save, "app.save", "Save")                               \
    X(Quit, "app.quit", "Quit")                               \
    X(ZoomIn, "app.zoom_in", "Zoom In")                       \
    X(ZoomOut, "app.zoom_out", "Zoom Out")                    \
    X(ZoomReset, "app.zoom_reset", "Reset Zoom")              \
    X(ReloadConfig, "app.reload_config", "Reload Settings and Key Bindings")
