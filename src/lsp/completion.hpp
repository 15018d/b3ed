// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Адаптер ответов LSP к общей модели дополнений хоста.
#include "core/completion.hpp"
#include "lsp/protocol.hpp"
namespace b3ed::lsp {
completion::CompletionList parse_completion(const json::Value& result, const TextSnapshot& text, Encoding enc);
struct SignatureHelp {
    std::string text;
    std::optional<std::pair<std::size_t, std::size_t>> parameter;
};
// Диапазоны label всегда в UTF-16, независимо от positionEncoding сервера.
SignatureHelp parse_signature_help(const json::Value& result);

}
