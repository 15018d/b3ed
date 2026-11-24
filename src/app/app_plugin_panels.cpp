// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Проверенные панели и представления: владение, исходные снимки и отложенные действия.
#include "app/editor_app.hpp"
namespace b3ed::app {
void EditorApp::hide_plugin_panel() {
    const auto& panel = layout_->output_panel();
    if (host_->focus() && host_->focus()->is_within(panel)) host_->set_focus(group_->active());
    for (auto** saved : {&focus_before_blur_, &focus_before_menu_, &focus_after_quick_})
        if (*saved && (*saved)->is_within(panel)) *saved = group_->active();
    layout_->set_output_panel_visible(false);
}
void EditorApp::refresh_plugin_panel() {
    const auto* data = active_plugin_panel_ ? plugin_panels_.find(*active_plugin_panel_) : nullptr;
    auto& panel = layout_->output_panel();
    const bool focused = host_->focus() && host_->focus()->is_within(panel);
    const bool blur = focus_before_blur_ && focus_before_blur_->is_within(panel);
    const bool menu = focus_before_menu_ && focus_before_menu_->is_within(panel);
    const bool quick = focus_after_quick_ && focus_after_quick_->is_within(panel);
    if (!data) {
        hide_plugin_panel(); panel.clear(); active_plugin_panel_.reset(); displayed_plugin_panel_.reset(); return;
    }
    if (data->form && active_plugin_panel_) {
        const auto state = plugin_forms_.find(*active_plugin_panel_);
        if (state == plugin_forms_.end()) return;
        auto spec = *data->form;
        for (std::size_t i = 0; i < spec.fields.size(); ++i) spec.fields[i].text = state->second.values[i];
        panel.set_form(data->owner + ": " + data->title, spec,
            displayed_plugin_panel_ != active_plugin_panel_ || displayed_form_revision_ != data->revision);
        panel.form()->set_state(state->second.busy, state->second.message, state->second.error);
        panel.form()->on_action = [this, key = *active_plugin_panel_, revision = data->revision](std::size_t index) {
            if (!pending_form_action_) pending_form_action_ = PendingFormAction{key, revision, index};
        };
        displayed_form_revision_ = data->revision;
    } else if (data->document_view && active_plugin_panel_) {
        const bool reset = displayed_plugin_panel_ != active_plugin_panel_;
        if (reset || displayed_form_revision_ != data->revision) {
            panel.set_document_view(data->title, *data->document_view, reset);
            displayed_form_revision_ = data->revision;
        }
        panel.document_view()->on_navigate = [this, key = *active_plugin_panel_, revision = data->revision](plugins::SourceRange range) {
            pending_view_navigation_ = PendingViewNavigation{key, revision, range};
        };
    } else { panel.set_content(data->owner + ": " + data->title, data->text, displayed_plugin_panel_ != active_plugin_panel_); }
    displayed_plugin_panel_ = active_plugin_panel_;
    layout_->layout();
    if (focused && !host_->focus()) host_->set_focus(panel.focus_target());
    if (blur) focus_before_blur_ = panel.focus_target();
    if (menu) focus_before_menu_ = panel.focus_target();
    if (quick) focus_after_quick_ = panel.focus_target();
}
void EditorApp::show_plugin_panel(const plugins::PanelStore::Key& key, bool focus) {
    if (!plugin_panels_.find(key)) return;
    if (!focus && layout_->terminal().visible()) return;
    if (!focus && host_->focus() && host_->focus()->is_within(layout_->output_panel()) && active_plugin_panel_ != key) return;
    if (active_plugin_panel_ != key) capture_plugin_form();
    active_plugin_panel_ = key;
    terminal_hide();
    for (auto** saved : {&focus_before_blur_, &focus_before_menu_, &focus_after_quick_})
        if (*saved == &layout_->terminal()) *saved = group_->active();
    refresh_plugin_panel(); layout_->set_output_panel_visible(true);
    if (focus) { close_popups(); host_->set_focus(layout_->output_panel().focus_target()); }
}
void EditorApp::apply_plugin_panels(const plugins::Update& source, std::span<const plugins::PanelOperation> operations) {
    const bool present = !overlay_open() && plugin_ui_context_error(source).empty();
    const auto owner = plugin_catalog_ ? std::ranges::find(plugin_catalog_->plugins, source.plugin, &plugins::Manifest::id) : std::vector<plugins::Manifest>::const_iterator{};
    for (const auto& op : operations) if (op.form) {
        const auto* id = source.context.find("buffer");
        if (!id || !id->as_integer() || !workspace_.find(static_cast<std::uint64_t>(id->as_integer().value_or(0))) ||
            !plugin_catalog_ || owner == plugin_catalog_->plugins.end()) { plugin_log(source.plugin + ": form requires an open source buffer", true); return; }
        if (views_of(*workspace_.find(static_cast<std::uint64_t>(id->as_integer().value_or(0)))).empty()) {
            plugin_log(source.plugin + ": form source view is closed", true); return;
        }
        for (const auto& action : op.form->actions)
            if (std::ranges::find(owner->commands, action.command, &plugins::Command::name) == owner->commands.end()) {
                plugin_log(source.plugin + ": unknown local form command", true); return;
            }
    }
    for (const auto& op : operations) if (op.document_view) {
        const auto* id = source.context.find("buffer"); const auto* version = source.context.find("version"); const auto* path = source.context.find("path");
        auto* buffer = id ? workspace_.find(static_cast<std::uint64_t>(id->as_integer().value_or(0))) : nullptr;
        if (!buffer || views_of(*buffer).empty() || !version || !std::cmp_equal(buffer->document().version(), version->as_integer().value_or(-1)) ||
            !path || *path != json::Value(buffer->path() ? fs::to_utf8(*buffer->path()) : "")) return;
    }
    const auto status = plugin_panels_.apply(source.plugin, operations);
    if (!status) { plugin_log(source.plugin + ": " + status.error().message, true); return; }
    for (const auto& op : operations) {
        const plugins::PanelStore::Key key{source.plugin, op.id};
        plugin_views_.erase(key);
        if (op.document_view && !op.close) {
            plugin_views_[key] = {static_cast<std::uint64_t>(source.context.find("buffer")->as_integer().value_or(0)),
                static_cast<std::uint64_t>(source.context.find("version")->as_integer().value_or(0)), *source.context.find("path")->as_string(),};
        }
        if (const auto found = plugin_forms_.find(key); found != plugin_forms_.end()) {
            plugins_->invalidate_resource(found->second.action); plugin_forms_.erase(found);
        }
        if (op.form && !op.close && plugin_panels_.find(key)) {
            const auto* buffer = source.context.find("buffer");
            auto& binding = plugin_forms_[key]; binding.buffer = static_cast<std::uint64_t>(buffer->as_integer().value_or(0));
            binding.revision = plugin_panels_.find(key)->revision; binding.message = op.form->message;
            for (const auto& field : op.form->fields) binding.values.push_back(field.text);
        }
    }
    if (quick_->is_open() && quick_->name() == "plugin_panels") quick_->refresh();
    std::optional<plugins::PanelStore::Key> show;
    bool focus = false;
    for (const auto& op : operations) {
        if (!op.close && op.show && present) { show = plugins::PanelStore::Key{source.plugin, op.id}; focus = op.focus; }
    }
    if (show && plugin_panels_.find(*show)) show_plugin_panel(*show, focus);
    else if (active_plugin_panel_ && (!plugin_panels_.find(*active_plugin_panel_) || layout_->output_panel().visible())) refresh_plugin_panel();
}
void EditorApp::clear_plugin_panels(std::string_view owner) {
    if (completion_ && completion_->from_plugin && (owner.empty() || completion_->plugin.empty() || completion_->plugin == owner)) completion_close();
    std::erase_if(plugin_views_, [&](const auto& entry) { return owner.empty() || entry.first.first == owner; });
    std::erase_if(plugin_forms_, [&](const auto& entry) {
        if (!owner.empty() && entry.first.first != owner) return false;
        plugins_->invalidate_resource(entry.second.action); return true;
    });
    if (owner.empty()) plugin_panels_.clear();
    else plugin_panels_.remove_owner(owner);
    if (quick_->is_open() && quick_->name() == "plugin_panels") quick_->refresh();
    if (!active_plugin_panel_ || !plugin_panels_.find(*active_plugin_panel_)) refresh_plugin_panel();
}
void EditorApp::close_plugin_panel() {
    if (!active_plugin_panel_) return;
    if (const auto state = plugin_forms_.find(*active_plugin_panel_); state != plugin_forms_.end()) {
        plugins_->invalidate_resource(state->second.action); plugin_forms_.erase(state);
    }
    plugin_views_.erase(*active_plugin_panel_);
    plugins::PanelOperation op; op.id = active_plugin_panel_->second; op.close = true;
    const auto status = plugin_panels_.apply(active_plugin_panel_->first, std::span(&op, 1));
    if (!status) { report_problem(status.error().message); return; }
    refresh_plugin_panel();
}
void EditorApp::capture_plugin_form() {
    if (!active_plugin_panel_ || !layout_->output_panel().form()) return;
    const auto found = plugin_forms_.find(*active_plugin_panel_);
    const auto* panel = plugin_panels_.find(*active_plugin_panel_);
    if (found == plugin_forms_.end() || !panel || !panel->form) return;
    auto values = layout_->output_panel().form()->values();
    if (plugins::form_arguments(*panel->form, values)) found->second.values = std::move(values);
}
void EditorApp::run_plugin_form_action() {
    if (const auto pending = std::exchange(pending_view_navigation_, std::nullopt); pending && !overlay_open() &&
        active_plugin_panel_ == pending->key && layout_->output_panel().visible()) {
        const auto* panel = plugin_panels_.find(pending->key);
        const auto binding = plugin_views_.find(pending->key);
        if (panel && panel->revision == pending->revision && binding != plugin_views_.end()) {
            auto* buffer = workspace_.find(binding->second.buffer);
            if (buffer && buffer->document().version() == binding->second.version &&
                (buffer->path() ? fs::to_utf8(*buffer->path()) : "") == binding->second.path && !views_of(*buffer).empty()) {
                activate_existing_view(*buffer);
                if (auto* view = group_->active()) {
                    close_popups();
                    view->controller().set_selections(SelectionSet(Selection{pending->range.start, pending->range.finish}));
                    view->controller().reveal_primary(); host_->set_focus(view);
                }
            } else { set_status("Preview is out of date; refresh it before navigating", false); }
        }
    }
    const auto action = std::exchange(pending_form_action_, std::nullopt);
    if (!action) return;
    const auto* current = plugin_panels_.find(action->key);
    if (active_plugin_panel_ == action->key && current && current->revision == action->revision) plugin_form_action(action->index);
}
void EditorApp::plugin_form_action(std::size_t index) {
    if (!active_plugin_panel_ || !layout_->output_panel().visible() || !layout_->output_panel().form() || overlay_open()) return;
    const auto* panel = plugin_panels_.find(*active_plugin_panel_);
    const auto state = plugin_forms_.find(*active_plugin_panel_);
    if (!panel || !panel->form || state == plugin_forms_.end() || state->second.busy || index >= panel->form->actions.size()) return;
    const auto& action = panel->form->actions[index]; if (action.disabled) return;
    auto* buffer = workspace_.find(state->second.buffer); if (!buffer || views_of(*buffer).empty()) return;
    auto values = layout_->output_panel().form()->values();
    auto args = plugins::form_arguments(*panel->form, values);
    if (!args) { state->second.message = args.error().message; state->second.error = true; refresh_plugin_panel(); return; }
    plugins_->invalidate_resource(state->second.action);
    state->second.action = std::make_shared<plugins::CancellationState>();
    auto context = plugin_context(buffer); context.resource = state->second.action;
    const auto submitted = plugins_->command(panel->owner, action.command, std::move(context), std::move(*args));
    state->second.busy = submitted.has_value(); state->second.error = !submitted;
    state->second.tasks.clear(); state->second.commands = submitted ? 1U : 0U;
    state->second.picks = 0;
    state->second.message = submitted ? action.label + "..." : submitted.error().message;
    state->second.version = buffer->document().version(); state->second.values = std::move(values);
    state->second.path = buffer->path() ? fs::to_utf8(*buffer->path()) : "";
    state->second.language = language_id(*buffer);
    refresh_plugin_panel(); force_redraw_ = true;
}
void EditorApp::finish_plugin_form(const plugins::Update& source, std::span<const plugins::TaskOperation> tasks,
                                   std::size_t commands, std::string message, bool error, bool pick) {
    if (!source.resource) return;
    for (auto& [key, form] : plugin_forms_) {
        if (form.action != source.resource) continue;
        if (source.command && form.commands > 0) --form.commands;
        form.commands += commands;
        if (source.reply && form.picks > 0) --form.picks;
        if (pick) ++form.picks;
        if (source.task_token != 0) std::erase_if(form.tasks, [&](const auto& entry) { return entry.first.first == source.plugin && entry.second == source.task_token; });
        for (const auto& task : tasks) {
            const auto id = std::pair{source.plugin, task.id};
            if (task.token > 0) form.tasks[id] = task.token;
            else form.tasks.erase(id);
        }
        if (error) { plugins_->invalidate_resource(form.action); form.tasks.clear(); form.commands = 0; form.picks = 0; }
        form.busy = form.commands > 0 || form.picks > 0 || !form.tasks.empty(); form.error = error;
        if (message.empty()) message = form.busy ? "Working..." : "Done";
        if (message.size() > 1024) {
            std::size_t end = 1024;
            while (end > 0 && utf8::is_continuation(static_cast<unsigned char>(message[end]))) --end;
            message.resize(end);
        }
        for (auto& c : message) if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
        form.message = std::move(message);
        if (active_plugin_panel_ == key) refresh_plugin_panel();
        break;
    }
}
void EditorApp::poll_plugin_forms() {
    std::vector<plugins::PanelStore::Key> closed;
    for (const auto& [key, view] : plugin_views_) {
        const auto* buffer = workspace_.find(view.buffer);
        if (!buffer || views_of(*buffer).empty()) closed.push_back(key);
    }
    for (auto& [key, form] : plugin_forms_) {
        auto* buffer = workspace_.find(form.buffer);
        if (!buffer || views_of(*buffer).empty()) { plugins_->invalidate_resource(form.action); closed.push_back(key); continue; }
        if (form.busy && (buffer->document().version() != form.version || language_id(*buffer) != form.language ||
            (buffer->path() ? fs::to_utf8(*buffer->path()) : "") != form.path || (form.action && form.action->cancelled))) {
            plugins_->invalidate_resource(form.action); form.busy = false; form.message = "Cancelled: document changed or task stopped";
            if (active_plugin_panel_ == key) refresh_plugin_panel();
        }
    }
    for (const auto& key : closed) {
        plugins::PanelOperation op; op.id = key.second; op.close = true;
        (void)plugin_panels_.apply(key.first, std::span(&op, 1)); plugin_forms_.erase(key); plugin_views_.erase(key);
    }
    if (!closed.empty()) refresh_plugin_panel();
}
void EditorApp::cancel_plugin_form_actions() {
    for (auto& [unused, form] : plugin_forms_) if (form.busy) {
        plugins_->invalidate_resource(form.action); form.busy = false; form.message = "Cancelled";
    }
    if (active_plugin_panel_ && plugin_forms_.contains(*active_plugin_panel_)) refresh_plugin_panel();
}
void EditorApp::select_plugin_panel() {
    if (plugin_panels_.all().empty()) { set_status("No plugin panels", false); return; }
    ui::QuickPanelSpec spec; spec.name = "plugin_panels"; spec.placeholder = "Show plugin panel";
    spec.items = [this](std::string_view query) {
        std::vector<ui::QuickItem> items;
        for (const auto& [key, data] : plugin_panels_.all())
            items.push_back({.id = key.first + "/" + key.second, .label = data.title, .detail = data.owner, .hint = data.id});
        ui::bounded_fuzzy_filter(items, query); return items;
    };
    spec.on_accept = [this](const ui::QuickItem* item, std::string_view) {
        if (item) {
            const auto slash = item->id.find('/');
            plugins::PanelStore::Key key{item->id.substr(0, slash), item->id.substr(slash + 1)};
            defer([this, key = std::move(key)] { show_plugin_panel(key, true); });
        }
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
}
}  // namespace b3ed::app
