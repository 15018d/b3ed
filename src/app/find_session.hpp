// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Сеанс поиска в документе: работник, исходный контекст, очередь действий и результаты.
// Доступ к состоянию — только из UI; отмена одновременно снимает ожидание и очередь.
#include <deque>
#include "core/selection.hpp"
#include "core/find_scope.hpp"
#include "core/search_history.hpp"
#include "core/signal.hpp"
#include "workspace/document_search.hpp"

namespace b3ed::ui { class EditorController; }
namespace b3ed::app {
struct FindSession {
    struct HistoryDraft {
        FindQuery query;
        std::string replacement;
        std::string where;
        friend bool operator==(const HistoryDraft&, const HistoryDraft&) = default;
    };
    struct Key {
        const ui::EditorController* editor = nullptr;
        std::uint64_t buffer = 0;
        std::uint64_t version = 0;
        std::optional<FindQuery> query;
        std::optional<std::vector<TextRange>> scope = std::nullopt;
        friend bool operator==(const Key&, const Key&) = default;
    };
    struct Pending {
        Key key;
        SelectionSet source;
        DocumentSearch::Mode mode;
        std::uint64_t generation;
        bool move_selection;
        std::optional<std::string> replacement = std::nullopt;
    };
    struct Action {
        DocumentSearch::Mode mode = DocumentSearch::Mode::kNext;
        std::optional<std::string> replacement;
    };
    explicit FindSession(std::function<void()> notify) : worker(std::move(notify)) {}
    void cancel() {
        worker.cancel();
        pending.reset();
        actions.clear();
        key = {};
    }
    void forget(const ui::EditorController& editor) {
        if (highlighted == &editor) highlighted = nullptr;
        if (key.editor == &editor) key = {};
        if (pending && pending->key.editor == &editor) cancel();
    }

    std::size_t anchor = 0;  // откуда искать по мере набора
    Key key;
    std::optional<Pending> pending;
    std::deque<Action> actions;
    std::optional<std::string> error;
    std::vector<TextRange> matches;
    bool truncated = false;
    ui::EditorController* highlighted = nullptr;
    std::uint64_t scope_buffer = 0;
    FindScope scope;
    FindScope seed;
    Connection scope_changed;
    SearchHistory history;
    std::optional<HistoryDraft> cleared_history;
    DocumentSearch worker;
};
}  // namespace b3ed::app
