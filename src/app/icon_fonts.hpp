// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Файлы и FreeType остаются в потоке загрузчика. В UI передаются только маски.
#include <filesystem>
#include <functional>

#include "ui/file_icons.hpp"

namespace b3ed::app {
Status prepare_icon_fonts(ui::IconTheme& theme, const std::filesystem::path& theme_directory,
                          const std::filesystem::path& user_directory, const json::Value& overrides,
                          float size_px, const std::function<bool()>& cancelled,
                          const std::filesystem::path& resource_root = {});
}  // namespace b3ed::app
