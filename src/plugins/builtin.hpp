// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Встроенные расширения используют тот же Lua-контракт и отдельные процессы.
#include "plugins/manifest.hpp"
namespace b3ed::plugins {
Result<Manifest> builtin_manifest(std::string_view id);
Result<std::string> plugin_source(const Manifest& manifest, std::string_view path);
}
