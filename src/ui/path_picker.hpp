// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Встроенный файловый диалог на быстрой панели: путь набирается в поле, список — содержимое
// каталога с нечётким поиском по началу имени. Enter на каталоге — войти в него, Tab —
// дополнить, "../" — вверх, "~" — домой. Работает везде (нет портала, удалённая сессия,
// тайловый WM) и целиком с клавиатуры; системный диалог — по настройке file_dialogs.

#include <filesystem>
#include <functional>
#include <string>

#include "ui/quick_panel.hpp"
#include "workspace/file_filter.hpp"

namespace b3ed::ui {

enum class PathPickerMode : std::uint8_t { kOpenFile, kOpenFolder, kSaveFile };

// NOLINTBEGIN(readability-redundant-member-init): явные «= {}» нужны GCC для designated init
struct PathPickerOptions {
    PathPickerMode mode = PathPickerMode::kOpenFile;
    std::filesystem::path start_dir = {};  // откуда начать (абсолютный)
    std::string suggested_name = {};        // «Сохранить как»: предлагаемое имя
    FileFilter filter = {};
    std::function<void()> wake = {};
};
// NOLINTEND(readability-redundant-member-init)

// Спецификация панели. on_pick — выбранный путь (панель после этого закрывается);
// set_query — заменить текст поля (переход в каталог).
QuickPanelSpec make_path_picker(const PathPickerOptions& options, std::function<void(std::filesystem::path)> on_pick,
                                std::function<void(std::string)> set_query);

// Текст поля для каталога: путь с разделителем в конце ("/home/me/src/").
std::string directory_query(const std::filesystem::path& dir);

}  // namespace b3ed::ui
