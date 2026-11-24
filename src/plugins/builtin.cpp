// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/builtin.hpp"
namespace b3ed::embedded {
extern const std::string_view markdown_plugin_json;
extern const std::string_view markdown_main_lua;
extern const std::string_view markdown_markdown_lua;
}
namespace b3ed::plugins {
Result<Manifest> builtin_manifest(std::string_view id) {
    if (id != "markdown") return Error{0, "Unknown builtin plugin"};
    auto manifest = parse_manifest(embedded::markdown_plugin_json);
    if (manifest) manifest->builtin = true;
    return manifest;
}
Result<std::string> plugin_source(const Manifest& manifest, std::string_view path) {
    if (!manifest.builtin) return read_resource(manifest.root, path);
    if (manifest.id == "markdown") {
        if (path == "main.lua") return std::string(embedded::markdown_main_lua);
        if (path == "markdown.lua") return std::string(embedded::markdown_markdown_lua);
    }
    return Error{0, "Unknown builtin plugin resource"};
}
}
