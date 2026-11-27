// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Снимки → очередь плагинов → проверка поколения/версии → одна пакетная правка.
#include "app/editor_app.hpp"
#include "plugins/effects.hpp"
#include "workspace/edit_batch.hpp"
#include "core/utf8.hpp"
#include <utility>

namespace b3ed::app {
namespace {
json::Value selections(const ui::EditorWidget* view) {
    json::Array array;
    if (view) {
        for (const auto& selection : view->controller().selections().all()) {
            if (array.size() >= 1024) break;
            json::Object item;
            item.set("start", static_cast<std::int64_t>(selection.start()));
            item.set("finish", static_cast<std::int64_t>(selection.end()));
            array.emplace_back(std::move(item));
        }
    }
    return array;
}
std::int64_t integer(const json::Value& context, std::string_view key) {
    const auto* value = context.find(key);
    return value ? value->as_integer().value_or(0) : 0;
}
}  // namespace
plugins::Context EditorApp::plugin_context(Buffer* buffer) {
    if (!buffer) buffer = active_buffer();
    const auto language = buffer ? language_id(*buffer) : std::string{};
    const auto layers = settings_->layer_values("plugin_settings", language);
    json::Object editor_settings;
    for (const auto& spec : settings_->schema().all())
        if (spec.per_language && spec.key != "plugin_settings") editor_settings.set(spec.key, settings_->get(spec.key, language));
    json::Object result;
    result.set("editor_settings", std::move(editor_settings));
    if (!buffer) { plugins::Context context; context.metadata = std::move(result); context.focus = plugin_focus_context(); context.settings = layers; return context; }
    ui::EditorWidget* view = group_->active();
    if (!view || buffer_of(view) != buffer) {
        const auto candidates = views_of(*buffer);
        view = candidates.empty() ? nullptr : candidates.front();
    }
    const auto& document = buffer->document();
    result.set("completion_generation", static_cast<std::int64_t>(completion_generation_));
    result.set("buffer", static_cast<std::int64_t>(buffer->id()));
    result.set("version", static_cast<std::int64_t>(document.version()));
    result.set("view", view ? static_cast<std::int64_t>(navigation_views_[view]) : 0);
    result.set("path", buffer->path() ? fs::to_utf8(*buffer->path()) : "");
    result.set("language", language_id(*buffer));
    result.set("selections", selections(view));
    result.set("selections_truncated", view && view->controller().selections().size() > 1024);
    const bool readable = document.text().size() <= (std::size_t{1} << 20U);
    result.set("read_only", document.read_only() || !readable);
    result.set("closed", false);
    return {std::move(result), readable ? std::optional(document.snapshot()) : std::nullopt, plugin_focus_context(), layers};
}
void EditorApp::reload_plugins() {
    if (!plugins_) return;
    cancel_plugin_pick("reload", false);
    clear_plugin_panels();
    plugin_decorations_.clear();
    plugin_changes_.clear();
    plugin_reload_depth_ = plugin_depth_;
    for (const auto& name : plugin_commands_) registry_.remove(name);
    plugin_commands_.clear(); plugin_catalog_.reset();
    std::erase_if(theme_choices_, [](const auto& choice) { return choice.id.starts_with("plugin:"); });
    std::erase_if(icon_theme_choices_, [](const auto& choice) { return choice.id.starts_with("plugin:"); });
    if (quick_->is_open() && (quick_->name() == "color_theme" || quick_->name() == "icon_theme")) quick_->refresh();
    std::vector<std::string> disabled;
    const auto value = settings_->get("disabled_plugins");
    if (value.as_array()) for (const auto& id : *value.as_array()) if (id.as_string()) disabled.push_back(*id.as_string());
    const auto root = settings_->get_bool("plugins") && options_.settings_file
        ? options_.settings_file->parent_path() / "plugins" : std::filesystem::path{};
    plugin_generation_ = plugins_->reload(root, std::move(disabled), settings_->get_bool("plugins"));
    force_redraw_ = true;
}
void EditorApp::plugin_log(std::string message, bool error) {
    if (message.size() > 32768 || !utf8::is_valid(message)) message = "Plugin message is invalid or exceeds its size limit";
    plugin_log_ += message + '\n';
    constexpr std::size_t kLogLimit = std::size_t{256} * 1024;
    if (plugin_log_.size() > kLogLimit) {
        const auto end = plugin_log_.find('\n', plugin_log_.size() - kLogLimit);
        plugin_log_.erase(0, end == std::string::npos ? plugin_log_.size() : end + 1);
    }
    if (error) { B3ED_WARN("plugins: {}", message); set_status(std::move(message), true); }
    else { B3ED_INFO("plugins: {}", message); }
}
void EditorApp::show_plugin_log() {
    for (const auto& buffer : workspace_.buffers()) {
        if (buffer->scratch() && buffer->name() == "Plugin Log") {
            auto& document = buffer->document();
            document.set_read_only(false);
            const auto changed = document.replace(0, document.text().size(), plugin_log_);
            document.set_read_only(true);
            if (!changed) set_status(changed.error().message, true);
            activate_existing_view(*buffer);
            return;
        }
    }
    auto& buffer = workspace_.new_untitled(plugin_log_);
    buffer.set_display_name("Plugin Log"); buffer.set_scratch(true); buffer.document().set_read_only(true);
    open_view(buffer);
}
void EditorApp::plugin_event(std::string name, Buffer* buffer) {
    if (name == "document_closed" && buffer && plugins_) {
        plugins_->invalidate_document(buffer->id()); plugin_changes_.erase(buffer->id());
    }
    if (!plugins_ || !plugin_catalog_ || plugin_startup_pending_ || plugin_catalog_->plugins.empty()) return;
    if (std::ranges::none_of(plugin_catalog_->plugins, [&](const auto& plugin) {
        return std::ranges::find(plugin.events, name) != plugin.events.end() || (name == "document_opened" && plugin.deferred_activation());
    })) return;
    auto context = plugin_context(buffer);
    if (name == "document_closed" && context.metadata.as_object()) {
        context.text.reset(); context.metadata.as_object()->set("closed", true); context.metadata.as_object()->set("read_only", true);
    }
    if (const auto status = plugins_->event(std::move(name), std::move(context), plugin_depth_); !status)
        plugin_log(status.error().message, true);
}
void EditorApp::plugin_document_changed(std::uint64_t buffer, const DocumentChange& change) {
    if (!plugins_ || !plugin_catalog_ || plugin_catalog_->plugins.empty()) return;
    plugins_->invalidate_document(buffer, static_cast<std::int64_t>(change.version));
    if (plugin_startup_pending_ || std::ranges::none_of(plugin_catalog_->plugins, [](const auto& plugin) {
        return std::ranges::find(plugin.events, "document_changed") != plugin.events.end();
    })) return;
    const char* cause = "edit";
    if (change.cause == ChangeCause::Undo) cause = "undo";
    if (change.cause == ChangeCause::Redo) cause = "redo";
    auto [entry, inserted] = plugin_changes_.try_emplace(buffer);
    auto& pending = entry->second;
    if (inserted) { pending.previous = change.version - 1; pending.cause = cause; }
    else if (pending.cause != cause) { pending.cause = "mixed"; }
    pending.version = change.version; pending.count = std::min(pending.count + 1, std::int64_t{1000000000}); pending.depth = plugin_depth_;
}
void EditorApp::poll_plugin_changes() {
    const auto changes = std::exchange(plugin_changes_, {});
    for (const auto& [id, change] : changes) {
        auto* buffer = workspace_.find(id);
        if (!buffer || !plugins_ || plugin_startup_pending_) continue;
        json::Object args; args.set("previous_version", static_cast<std::int64_t>(change.previous));
        args.set("version", static_cast<std::int64_t>(change.version)); args.set("cause", change.cause); args.set("count", change.count);
        const auto status = plugins_->event("document_changed", plugin_context(buffer), change.depth, std::move(args));
        if (!status) plugin_log(status.error().message, true);
    }
}
void EditorApp::poll_plugins() {
    poll_plugin_forms();
    poll_plugin_pick();
    for (const auto& update : plugins_->take()) {
        if (update.generation != plugin_generation_) continue;
        if (update.automatic && !update.stopped && ((update.document && update.document->cancelled) || (update.task && update.task->cancelled) || (update.resource && update.resource->cancelled))) continue;
        if (update.stopped) {
            cancel_plugin_pick("stopped", false, false, update.plugin);
            clear_plugin_panels(update.plugin);
            plugin_decorations_.remove_owner(update.plugin);
        }
        if (update.catalog) {
            plugin_catalog_ = update.catalog;
            plugin_startup_pending_ = true;
            language_loader_->submit(plugin_catalog_, language_catalog_);
            reload_themes();
            for (const auto& diagnostic : plugin_catalog_->diagnostics) plugin_log(diagnostic, true);
            for (const auto& plugin : plugin_catalog_->plugins) {
                for (const auto& command : plugin.commands) {
                    const auto name = plugins::command_id(plugin, command.name);
                    const auto status = registry_.add({name, plugin.name + ": " + command.title, false},
                        [this, id = plugin.id, local = command.name](const json::Object& args) {
                            auto context = plugin_context(); context.resource = plugin_command_resource_;
                            return plugins_->command(id, local, std::move(context), args, plugin_depth_);
                        });
                    if (status) plugin_commands_.push_back(name);
                    else plugin_log(status.error().message, true);
                }
            }
            if (quick_->is_open() && quick_->name() == "command_palette") quick_->refresh();
            plugin_log("Loaded " + std::to_string(plugin_catalog_->plugins.size()) + " plugin manifests");
            force_redraw_ = true;
            continue;
        }
        const auto* captured = update.context.find("text");
        auto plan = plugins::plan_effects(update.result, captured && captured->as_string() ? std::string_view(*captured->as_string()) : std::string_view{});
        if (!plan) {
            finish_plugin_form(update, {}, 0, plan.error().message, true);
            if (const auto* effects = update.result.find("effects"); effects && effects->as_array() && effects->as_array()->size() <= 64) {
                for (const auto& effect : *effects->as_array()) {
                    const auto* type = effect.find("type"); const auto* token = effect.find("token");
                    if (type && type->as_string() && *type->as_string() == "quick_pick" && token && token->is_integer() && token->as_integer().value_or(0) > 0)
                        reject_plugin_pick(update, token->as_integer().value_or(0), "invalid", false);
                }
            }
            plugin_log(update.plugin + ": " + plan.error().message, true); continue;
        }
        auto& pick = plan->quick_pick;
        finish_plugin_form(update, plan->tasks,
            static_cast<std::size_t>(std::ranges::count_if(plan->commands, [](const auto& command) { return command.name.starts_with("plugin."); })), plan->status, false, pick.has_value());
        // Запуски и отмена tasks уже обработаны сервисом; UI применяет остальные эффекты.
        if (!plan->decorations.empty()) {
            apply_plugin_decorations(update, plan->decorations);
            for (const auto& message : plan->logs) plugin_log(update.plugin + ": " + message);
            if (!plan->status.empty()) set_status(update.plugin + ": " + plan->status, false);
            continue;
        }
        if (plan->completions) {
            apply_plugin_completions(update, std::move(*plan->completions));
            for (const auto& message : plan->logs) plugin_log(update.plugin + ": " + message);
            if (!plan->status.empty()) set_status(update.plugin + ": " + plan->status, false);
            continue;
        }
        if (!plan->panels.empty()) {
            apply_plugin_panels(update, plan->panels);
            for (const auto& message : plan->logs) plugin_log(update.plugin + ": " + message);
            if (!plan->status.empty()) set_status(update.plugin + ": " + plan->status, false);
            continue;
        }
        if (pick) {
            for (const auto& message : plan->logs) plugin_log(update.plugin + ": " + message);
            if (!plan->status.empty()) set_status(update.plugin + ": " + plan->status, false);
            show_plugin_pick(update, std::move(*pick)); continue;
        }
        apply_plugin_edit_commands(update, std::move(*plan));
    }
}
void EditorApp::apply_plugin_edit_commands(const plugins::Update& update, plugins::Effects plan) {
    if (update.generation != plugin_generation_ ||
        (update.automatic && ((update.document && update.document->cancelled) ||
                              (update.task && update.task->cancelled) ||
                              (update.resource && update.resource->cancelled))))
        return;
    const auto* captured = update.context.find("text");
    Buffer* buffer = workspace_.find(static_cast<std::uint64_t>(integer(update.context, "buffer")));
    if (!plan.edits.empty() || !plan.commands.empty()) {
        if (integer(update.context, "buffer") != 0 &&
            (!buffer || buffer->document().version() != static_cast<std::uint64_t>(integer(update.context, "version")) ||
             !update.context.find("path") || *update.context.find("path") != json::Value(buffer->path() ? fs::to_utf8(*buffer->path()) : ""))) {
            finish_plugin_form(update, {}, 0, "Document changed; result discarded", true);
            plugin_log(update.plugin + ": document changed; result discarded", true); return;
        }
        bool known = true;
        for (const auto& command : plan.commands) if (!registry_.find(command.name)) known = false;
        if (!known) { finish_plugin_form(update, {}, 0, "Unknown requested command", true); plugin_log(update.plugin + ": unknown requested command", true); return; }
        if (!plan.commands.empty()) {
            if (update.focus != plugin_focus_context()) { finish_plugin_form(update, {}, 0, "Focus changed; commands discarded", true); plugin_log(update.plugin + ": focus changed; commands discarded", true); return; }
            const auto* focused = dynamic_cast<ui::EditorWidget*>(host_->focus());
            const bool editor_command = std::ranges::any_of(plan.commands, [](const auto& command) { return command.name.starts_with("editor."); });
            if (editor_command && focused && focused != group_->active()) {
                finish_plugin_form(update, {}, 0, "Editor commands cannot target a UI input field", true);
                plugin_log(update.plugin + ": editor commands cannot target a UI input field", true); return;
            }
            auto* view = group_->active();
            const auto* original = update.context.find("selections");
            const std::uint64_t current_view = view ? navigation_views_[view] : 0;
            if (!std::cmp_equal(current_view, integer(update.context, "view")) ||
                (view && (!original || selections(view) != *original || view->controller().selections().size() > 1024))) {
                finish_plugin_form(update, {}, 0, "Active view changed; commands discarded", true);
                plugin_log(update.plugin + ": active view changed; commands discarded", true); return;
            }
        }
    }
    if (!plan.edits.empty()) {
        const auto* readonly = update.context.find("read_only");
        if (!buffer || !captured || !readonly || readonly->as_bool() != false) {
            finish_plugin_form(update, {}, 0, "Document snapshot is not editable", true);
            plugin_log(update.plugin + ": document snapshot is not editable", true); return;
        }
        SelectionSet before;
        const auto views = views_of(*buffer);
        if (!views.empty()) before = views.front()->controller().selections();
        BufferEdit edit{buffer, static_cast<std::uint64_t>(integer(update.context, "version")), std::move(plan.edits), before};
        const auto old_depth = std::exchange(plugin_depth_, update.depth + 1);
        const auto status = apply_edit_batch(std::span(&edit, 1));
        plugin_depth_ = old_depth;
        if (!status && status.error().code == kDiskVerificationPending) {
            plan.edits = std::move(edit.replacements);
            Buffer* target = buffer;
            (void)defer_disk_action(std::span(&target, 1),
                                    [this, update, plan = std::move(plan)]() mutable {
                                        apply_plugin_edit_commands(update, std::move(plan));
                                    });
            return;
        }
        if (!status) { finish_plugin_form(update, {}, 0, status.error().message, true); plugin_log(update.plugin + ": " + status.error().message, true); return; }
    }
    for (const auto& message : plan.logs) plugin_log(update.plugin + ": " + message);
    if (!plan.status.empty()) set_status(update.plugin + ": " + plan.status, false);
    const auto depth = std::exchange(plugin_depth_, update.depth + 1);
    const auto resource = std::exchange(plugin_command_resource_, update.resource);
    for (const auto& command : plan.commands) {
        if (update.generation != plugin_generation_) break;
        // Предыдущая команда могла открыть overlay или переключить вкладку.
        if (update.focus != plugin_focus_context()) {
            finish_plugin_form(update, {}, 0, "Focus changed; remaining commands discarded", true);
            plugin_log(update.plugin + ": focus changed; remaining commands discarded", true); break;
        }
        if (const auto status = registry_.execute(command.name, command.args); !status) {
            finish_plugin_form(update, {}, 0, status.error().message, true);
            set_status(status.error().message, true); break;
        }
    }
    plugin_depth_ = depth;
    plugin_command_resource_ = resource;
    force_redraw_ = true;
}
}  // namespace b3ed::app
