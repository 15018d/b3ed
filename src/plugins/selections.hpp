// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once

// Снимок выделений вида для Lua и проверка адресата отложенной команды.
#include "core/json.hpp"
#include "core/selection.hpp"

namespace b3ed { class TextSnapshot; }

namespace b3ed::plugins {
void set_selection_context(json::Object& context, const SelectionSet* selections);
void set_selected_text(json::Object& context, const TextSnapshot& snapshot);
bool selections_match(const json::Value& context, const SelectionSet& current);
}  // namespace b3ed::plugins
