// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Сеанс сниппета одного вида: диапазоны, переходы и атомарные правки повторов.
// Текст принадлежит Document. Чужая правка завершает сеанс, собственная отмена
// восстанавливает ограниченный снимок диапазонов по состоянию истории.

#include <map>
#include <optional>

#include "core/document.hpp"
#include "core/snippet.hpp"

namespace b3ed {

struct PlacedSnippet {
    ExpandedSnippet snippet;
    std::size_t offset = 0;
};
enum class SnippetEdit { Insert, Backspace, Delete, WordBackspace, WordDelete };
Selection snippet_initial_selection(const ExpandedSnippet& snippet, std::size_t offset);

class SnippetSession {
public:
    void start(const Document& doc, SelectionSet& selections, std::vector<PlacedSnippet> snippets,
               std::size_t primary_instance = 0);
    bool active() const noexcept { return active_; }
    bool valid_for(const SelectionSet& selections) const noexcept;
    bool has_choices() const noexcept;
    bool applying() const noexcept { return applying_; }
    void cancel() noexcept;
    void restore(HistoryState state);
    std::optional<Status> edit(Document& doc, SelectionSet& selections, SnippetEdit action,
                               std::span<const std::string_view> texts = {});
    Status move(Document& doc, SelectionSet& selections, bool previous);
    Status choose(Document& doc, SelectionSet& selections, bool previous);

private:
    struct Instance {
        std::vector<SnippetField> fields;
        TextRange scope;
    };
    struct Frame {
        std::vector<Instance> instances;
        std::uint32_t index = 0;
        std::size_t primary = 0;
    };
    struct Update {
        std::size_t instance;
        std::size_t ordinal;
        TextRange range;
        std::string text;
    };
    struct Binding {
        std::size_t instance;
        std::size_t field;
    };
    static std::vector<Binding> bindings(const Frame& frame);
    static SelectionSet selected(const Frame& frame, std::span<const std::size_t> offsets = {},
                                 bool whole = true);
    Status apply(Document& doc, SelectionSet& selections, std::vector<Update> updates, Frame next,
                 std::span<const std::size_t> offsets = {}, bool whole = true);
    std::vector<std::uint32_t> indices() const;
    void remember(HistoryState state);
    Frame current_;
    std::map<HistoryState, Frame> frames_;
    bool active_ = false;
    bool applying_ = false;
};
}  // namespace b3ed
