// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Официальные плагины в тестах читаются с диска тем же путём, что пользовательские.
#include "plugins/manifest.hpp"
#include "tests/source_path.hpp"

namespace b3ed::test {
inline std::filesystem::path plugin_package_path(std::string_view id) {
    return source_path("resources/plugins") / fs::from_utf8(id);
}
inline Result<plugins::Manifest> plugin_package(std::string_view id) {
    const auto root = plugin_package_path(id);
    const auto source = plugins::read_resource(root, "plugin.json");
    if (!source) return source.error();
    auto manifest = plugins::parse_manifest(*source);
    if (manifest) manifest->root = root;
    return manifest;
}
}  // namespace b3ed::test
