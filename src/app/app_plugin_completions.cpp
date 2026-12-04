// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Дополнения Lua используют общий popup и транзакцию вставки сниппетов.
#include "app/editor_app.hpp"
namespace b3ed::app {
void EditorApp::request_plugin_completions(bool explicit_invoke, std::string_view trigger) {
    auto* buffer = active_buffer(); auto* view = group_->active();
    if (!plugins_ || !plugin_catalog_ || plugin_startup_pending_ || !buffer || !view || overlay_open() || host_->focus() != view ||
        view->controller().snippet_active() || buffer->document().read_only() || view->controller().selections().size() != 1 ||
        !view->controller().selections().primary().empty() || buffer->document().text().size() > (1U << 20U)) return;
    const auto language = language_id(*buffer);
    const auto path = buffer->path() ? fs::to_utf8(*buffer->path()) : "";
    if (std::ranges::none_of(plugin_catalog_->plugins, [&](const auto& plugin) {
        return plugin_owner_active(plugin_generation_, plugin.id) && plugins::matches_activation(plugin, language, path) &&
               std::ranges::find(plugin.events, "completion_requested") != plugin.events.end();
    })) return;
    // Новое поколение отменяет также ответ, пришедший после Escape или другого запроса.
    completion_close();
    Completion pending;
    pending.buffer = buffer->id(); pending.view = view; pending.version = buffer->document().version();
    pending.from_plugin = true; pending.caret = view->controller().selections().primary().head;
    pending.word_start = pending.caret;
    completion_ = std::move(pending);
    json::Object args; args.set("explicit", explicit_invoke); args.set("trigger", std::string(trigger));
    const auto status = plugins_->event("completion_requested", plugin_context(buffer), plugin_depth_, std::move(args));
    if (!status) { completion_close(); plugin_log(status.error().message, true); }
}
void EditorApp::apply_plugin_completions(const plugins::Update& source, plugins::CompletionSpec spec) {
    const auto* generation = source.context.find("completion_generation");
    if (!generation || !std::cmp_equal(completion_generation_, generation->as_integer().value_or(-1)) ||
        overlay_open() || !plugin_ui_context_error(source).empty()) return;
    auto* buffer = active_buffer(); auto* view = group_->active();
    if (!buffer || !view || host_->focus() != view || view->controller().snippet_active() || buffer->document().read_only() ||
        view->controller().selections().size() != 1 || !view->controller().selections().primary().empty()) return;
    const auto caret = view->controller().selections().primary().head;
    if (spec.range.start > caret || spec.range.finish < caret || spec.items.empty()) return;
    // Первый ответ занимает список; несколько плагинов не перетирают выбор пользователя.
    if (!completion_ || !completion_->from_plugin || !completion_->waiting) return;
    Completion state; state.buffer = buffer->id(); state.view = view; state.plugin = source.plugin;
    state.from_plugin = true;
    state.version = buffer->document().version(); state.word_start = spec.range.start; state.caret = caret; state.waiting = false;
    for (const auto& item : spec.items) {
        completion::CompletionItem entry; entry.label = item.label; entry.detail = item.detail; entry.kind = "ext";
        entry.filter = item.label; entry.sort = item.label; entry.insert = item.text;
        entry.edit_start = spec.range.start; entry.edit_end = spec.range.finish;
        if (item.snippet) entry.snippet_source = item.text;
        state.list.items.push_back(std::move(entry));
    }
    completion_ = std::move(state); completion_show();
}
}
