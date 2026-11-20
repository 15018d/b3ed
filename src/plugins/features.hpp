// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Контракты API: общий реестр для загрузчика, хоста и запросов из Lua.
#include <span>
#include <string>
#include <string_view>
#include "core/result.hpp"

namespace b3ed::plugins {
inline constexpr int kApiVersion = 1;
struct Feature { std::string_view id; std::string_view description; };
std::span<const Feature> available_features() noexcept;
bool feature_id_ok(std::string_view id) noexcept;
bool has_feature(std::string_view id) noexcept;
Status check_required_features(std::span<const std::string> required);
}  // namespace b3ed::plugins
