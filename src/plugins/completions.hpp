// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Дополнения привязаны к одному снимку и одному запросу у каретки.
#include "plugins/document_view.hpp"
namespace b3ed::plugins {
struct CompletionItem { std::string label; std::string detail; std::string text; bool snippet = false; };
struct CompletionSpec { SourceRange range; std::vector<CompletionItem> items; };
Result<CompletionSpec> parse_completions(const json::Value& value, std::string_view source);
}
