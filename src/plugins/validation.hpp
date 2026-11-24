// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Общий контракт имён плагинов, настроек, задач, UI-ресурсов и возможностей API.
#include <algorithm>
#include <string_view>

namespace b3ed::plugins {
inline bool valid_id(std::string_view id) noexcept {
    return !id.empty() && id.size() <= 80 && id.front() >= 'a' && id.front() <= 'z' &&
        std::ranges::all_of(id, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        });
}
}  // namespace b3ed::plugins
