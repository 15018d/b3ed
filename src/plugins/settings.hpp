// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Декларации и разрешение настроек одного владельца; выполняются в потоке сервиса.
#include "plugins/manifest.hpp"

namespace b3ed::plugins {
Result<std::vector<config::SettingSpec>> parse_settings(const json::Value& value);
struct ResolvedSettings {
    json::Object values;
    std::vector<std::string> diagnostics;
};
ResolvedSettings resolve_settings(const Manifest& manifest, const config::SettingLayers& layers);
}  // namespace b3ed::plugins
