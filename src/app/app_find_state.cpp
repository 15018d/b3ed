// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Области поиска и история полей: состояние UI, привязка к документу и сохранение сессии.
#include "app/editor_app.hpp"
namespace b3ed::app {
void EditorApp::sync_find_scope(bool capture_seed) {
    const auto* buffer = active_buffer();
    const auto* target = find_target();
    if (!buffer || !target) return;
    const auto& panel = layout_->find_panel();
    if (find_.scope_buffer != buffer->id()) {
        find_.scope_changed = {};
        find_.scope_buffer = buffer->id();
        find_.seed = FindScope::from_selections(target->selections());
        find_.scope = panel.in_selection() ? find_.seed : FindScope{};
        find_.scope_changed =
            target->document_ptr()->on_change().connect([this](const DocumentChange& change) {
                find_.scope.map(change.changes);
                find_.seed.map(change.changes);
                find_.anchor = map_offset(find_.anchor, change.changes, Bias::Before);
            });
    } else if (capture_seed && !panel.in_selection()) {
        find_.seed = FindScope::from_selections(target->selections());
    }
}
std::optional<std::vector<TextRange>> EditorApp::current_find_scope() const {
    if (!layout_->find_panel().in_selection()) return std::nullopt;
    return find_.scope.ranges();
}
void EditorApp::toggle_find_selection() {
    auto& panel = layout_->find_panel();
    if (!panel.visible() && panel.in_selection()) {
        find_.cancel();
        panel.set_in_selection(false);
        return;
    }
    if (!panel.visible() || panel.mode() == ui::FindMode::kFindInFiles) {
        show_find_selection();
        return;
    }
    sync_find_scope();
    if (!panel.in_selection()) {
        find_.scope = find_.seed;
        if (!find_.scope.has_text()) {
            if (const auto* target = find_target())
                find_.scope = FindScope::from_selections(target->selections());
        }
        if (!find_.scope.has_text()) {
            panel.set_status("Select text to search within", true);
            return;
        }
    }
    find_.cancel();
    panel.set_in_selection(!panel.in_selection());
}
void EditorApp::show_find_selection() {
    const auto* target = find_target();
    if (!target) return;
    const auto scope = FindScope::from_selections(target->selections());
    if (!scope.has_text()) {
        set_status("Select text to search within", true);
        return;
    }
    sync_find_scope();
    find_.scope = scope;
    find_.seed = scope;
    layout_->find_panel().set_in_selection(true);
    show_find(ui::FindMode::kFind);
}
void EditorApp::remember_find(bool explicit_action) {
    const auto& panel = layout_->find_panel();
    const auto query = panel.query();
    if (query.pattern.empty()) return;
    const FindSession::HistoryDraft draft{query, panel.text(ui::FindPanel::Field::kReplace),
                                          panel.text(ui::FindPanel::Field::kWhere),};
    if (!explicit_action && find_.cleared_history == draft) return;
    find_.cleared_history.reset();
    bool changed = find_.history.queries.remember(query);
    if (panel.mode() == ui::FindMode::kReplace)
        changed = find_.history.replacements.remember(panel.text(ui::FindPanel::Field::kReplace)) ||
                  changed;
    if (panel.mode() == ui::FindMode::kFindInFiles)
        changed =
            find_.history.locations.remember(panel.text(ui::FindPanel::Field::kWhere)) || changed;
    if (changed) touch_session();
}
void EditorApp::step_find_history(int direction) {
    const auto field = find_field();
    if (!field) return;
    auto& panel = layout_->find_panel();
    if (*field == ui::FindPanel::Field::kFind) {
        if (const auto query = find_.history.queries.step(direction, panel.query()))
            panel.set_query(*query);
    } else {
        auto& history = *field == ui::FindPanel::Field::kReplace ? find_.history.replacements
                                                                 : find_.history.locations;
        if (const auto value = history.step(direction, panel.text(*field)))
            panel.set_text(*field, *value);
    }
}
void EditorApp::clear_find_history() {
    const auto& panel = layout_->find_panel();
    find_.cleared_history =
        FindSession::HistoryDraft{panel.query(), panel.text(ui::FindPanel::Field::kReplace),
                                  panel.text(ui::FindPanel::Field::kWhere),};
    find_.history = {};
    touch_session();
    set_status("Search history cleared", false);
}
}  // namespace b3ed::app
