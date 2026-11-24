// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Вторичные деревья Markdown: исходные байтовые координаты, общий снимок и отмена.
#include "syntax/language.hpp"
struct TSTree;
namespace b3ed::syntax {
struct EmbeddedTree {
    std::shared_ptr<const Language> language;
    TSTree* tree = nullptr;
    EmbeddedTree(std::shared_ptr<const Language> lang, TSTree* value);
    EmbeddedTree(const EmbeddedTree&) = delete;
    EmbeddedTree& operator=(const EmbeddedTree&) = delete;
    EmbeddedTree(EmbeddedTree&& other) noexcept;
    EmbeddedTree& operator=(EmbeddedTree&& other) noexcept;
    ~EmbeddedTree();
};
std::optional<std::vector<EmbeddedTree>> parse_markdown_embeddings(
    const TSTree* tree, const TextSnapshot& text, const std::function<bool()>& cancelled);
}  // namespace b3ed::syntax
