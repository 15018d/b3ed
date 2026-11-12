// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// UI владеет панелью и исходным снимком; Lua-функция живёт только в своём процессе.
#include "app/editor_app.hpp"
#include "core/case_fold.hpp"

namespace b3ed::app {
struct EditorApp::PluginPick {
    plugins::Update source;
    plugins::QuickPickRequest request;
};
namespace {
bool subsequence(std::string_view query, std::string_view label) {
    std::size_t wanted = 0;
    for (std::size_t index = 0; index < label.size() && wanted < query.size();) {
        const auto candidate = utf8::decode(label, index);
        const auto next = utf8::decode(query, wanted);
        if (simple_fold(candidate.cp) == simple_fold(next.cp)) wanted += next.len;
        index += candidate.len;
    }
    return wanted == query.size();
}
std::int64_t integer(const json::Value& value, std::string_view key) {
    const auto* item = value.find(key); return item ? item->as_integer().value_or(0) : 0;
}
json::Value cancelled(std::string reason, std::string query = {}) {
    if (!utf8::is_valid(query)) query.clear();
    // Вставленный пользователем запрос может быть длиннее полей дескриптора.
    if (query.size() > 512) {
        std::size_t end = 512;
        while (end > 0 && utf8::is_continuation(static_cast<unsigned char>(query[end]))) --end;
        query.resize(end);
    }
    json::Object answer; answer.set("cancelled", true); answer.set("reason", std::move(reason));
    answer.set("query", std::move(query)); return answer;
}
}
std::string EditorApp::plugin_focus_context() const {
    auto* focus = host_->focus();
    if (!focus) return "none";
    if (auto* editor = dynamic_cast<ui::EditorWidget*>(focus)) {
        const auto view = navigation_views_.find(editor);
        if (view != navigation_views_.end()) return "view:" + std::to_string(view->second);
    }
    if (quick_->is_open() && focus->is_within(*quick_)) return "overlay:" + quick_->name();
    std::string path = "widget";
    for (auto* current = focus; current && current->parent(); current = current->parent()) {
        const auto& children = current->parent()->children();
        const auto found = std::ranges::find_if(children, [&](const auto& child) { return child.get() == current; });
        path += "/" + std::to_string(found - children.begin());
    }
    return path;
}
std::string_view EditorApp::plugin_ui_context_error(const plugins::Update& source, bool allow_picker) const {
    const auto& context = source.context;
    const auto id = integer(context, "buffer");
    if (id != 0) {
        const auto* buffer = workspace_.find(static_cast<std::uint64_t>(id));
        const auto* path = context.find("path");
        if (!buffer || !std::cmp_equal(buffer->document().version(), integer(context, "version")) ||
            !path || *path != json::Value(buffer->path() ? fs::to_utf8(*buffer->path()) : "")) return "document changed";
    }
    auto* view = group_->active();
    const auto found = navigation_views_.find(view);
    const std::uint64_t current = found == navigation_views_.end() ? 0 : found->second;
    if (!std::cmp_equal(current, integer(context, "view"))) return "active view changed";
    const bool own_picker = allow_picker && plugin_pick_ && quick_->is_open() && quick_->name() == "plugin_quick_pick" &&
        host_->focus() && host_->focus()->is_within(*quick_);
    if (!own_picker && source.focus != plugin_focus_context()) return "focus changed";
    if (view) {
        const auto* original = context.find("selections");
        if (!original || !original->as_array() || view->controller().selections().size() != original->as_array()->size()) return "selection changed";
        std::size_t index = 0;
        for (const auto& selection : view->controller().selections().all()) {
            const auto& saved = (*original->as_array())[index++];
            if (!std::cmp_equal(selection.start(), integer(saved, "start")) || !std::cmp_equal(selection.end(), integer(saved, "finish"))) return "selection changed";
        }
    }
    return {};
}
void EditorApp::reply_plugin_pick(const plugins::Update& source, std::int64_t token, json::Value answer, bool user, bool invoke) {
    if (source.generation != plugin_generation_) return;
    const auto status = plugins_->reply(source.plugin, source.generation, token, source.context,
        std::move(answer), user ? 0 : source.depth + 1, invoke, source.focus);
    if (!status) plugin_log(source.plugin + ": " + status.error().message, true);
}
void EditorApp::reject_plugin_pick(const plugins::Update& source, std::int64_t token, std::string reason, bool invoke) {
    reply_plugin_pick(source, token, cancelled(std::move(reason)), false, invoke);
}
void EditorApp::show_plugin_pick(const plugins::Update& source, plugins::QuickPickRequest request) {
    if (source.generation != plugin_generation_) return;
    if (overlay_open()) { reject_plugin_pick(source, request.token, "busy"); return; }
    if (!plugin_ui_context_error(source).empty()) { reject_plugin_pick(source, request.token, "stale"); return; }
    auto state = std::make_shared<PluginPick>(); state->source = source; state->source.result = {};
    state->request = std::move(request);
    ui::QuickPanelSpec spec;
    spec.name = "plugin_quick_pick";
    spec.placeholder = state->request.options.placeholder;
    spec.initial_text = state->request.options.initial_text;
    spec.items = [state](std::string_view query) {
        std::vector<ui::QuickItem> items;
        if (query.size() > 512) return items;
        items.reserve(state->request.options.items.size());
        for (const auto& item : state->request.options.items)
            items.push_back({.id = item.id, .label = item.label, .detail = item.detail, .hint = item.hint, .disabled = item.disabled});
        std::size_t work = 0;
        for (const auto& item : items) work += query.size() * item.label.size();
        if (work <= std::size_t{256} * 1024) ui::fuzzy_filter(items, query);
        else std::erase_if(items, [&](const auto& item) { return !subsequence(query, item.label); });
        return items;
    };
    spec.on_accept = [this, weak = std::weak_ptr(state)](const ui::QuickItem* item, std::string_view query) {
        const auto current = weak.lock();
        if (!current || plugin_pick_ != current) return ui::QuickAccept::kClose;
        if (!item) return ui::QuickAccept::kKeepOpen;
        if (item->disabled) { quick_->set_message("This item is unavailable", true); return ui::QuickAccept::kKeepOpen; }
        json::Value answer = cancelled("stale");
        const bool valid = plugin_ui_context_error(current->source, true).empty();
        if (valid) {
            const auto& items = current->request.options.items;
            const auto original = std::ranges::find(items, item->id, &plugins::QuickPickItem::id);
            if (original == items.end()) return ui::QuickAccept::kKeepOpen;
            json::Object accepted; accepted.set("cancelled", false); accepted.set("reason", "accepted");
            accepted.set("id", item->id); accepted.set("index", static_cast<std::int64_t>(original - items.begin()) + 1);
            accepted.set("query", utf8::is_valid(query) ? std::string(query) : std::string{}); answer = std::move(accepted);
        }
        plugin_pick_.reset();
        defer([this, current, answer = std::move(answer), valid]() mutable {
            reply_plugin_pick(current->source, current->request.token, std::move(answer), valid);
        });
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
    plugin_pick_ = std::move(state);
}
void EditorApp::cancel_plugin_pick(std::string reason, bool notify, bool user, std::string_view owner) {
    if (!plugin_pick_ || (!owner.empty() && plugin_pick_->source.plugin != owner)) return;
    const auto current = std::exchange(plugin_pick_, {});
    auto query = quick_->query();
    if (quick_->is_open() && quick_->name() == "plugin_quick_pick") {
        auto* focus = host_->focus();
        if (!focus || !focus->is_within(*quick_)) focus_after_quick_ = focus ? focus : group_->active();
        close_overlay();
    }
    if (notify) reply_plugin_pick(current->source, current->request.token, cancelled(std::move(reason), std::move(query)), user);
}
void EditorApp::poll_plugin_pick() {
    if (plugin_pick_ && !plugin_ui_context_error(plugin_pick_->source, true).empty()) cancel_plugin_pick("stale");
}
}  // namespace b3ed::app
