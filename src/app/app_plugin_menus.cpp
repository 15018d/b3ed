// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Меню расширений: неизменяемая цель щелчка и запуск после фонового открытия файла.
#include "app/editor_app.hpp"

namespace b3ed::app {
void EditorApp::append_plugin_menu(std::string_view menu, std::vector<ui::MenuRow>& rows) {
    if (!plugin_catalog_) return;
    std::string path;
#if B3ED_WITH_TOOLS
    bool directory = false;
#else
    const bool directory = false;
#endif
    json::Object target;
    if (const auto* buffer = active_buffer(); buffer && buffer->path()) {
        path = fs::to_utf8(*buffer->path());
        target.set("source", "editor");
    }
#if B3ED_WITH_TOOLS
    if (menu == "context.sidebar") {
        const auto selected = layout_->sidebar().selected();
        const auto* node = selected ? sidebar_node(*selected) : nullptr;
        if (!node) return;
        path = fs::to_utf8(node->path);
        directory = node->is_dir;
        target.set("source", "sidebar");
    }
#endif
    if (!path.empty()) {
        target.set("path", path);
        target.set("is_directory", directory);
    }
    bool first = true;
    for (const auto& plugin : plugin_catalog_->plugins) {
        for (const auto& item : plugin.menus) {
            if (!plugins::matches_menu(item, menu, path, directory)) continue;
            const auto command = plugins::command_id(plugin, item.command);
            const auto* info = registry_.find(command);
            if (!info) continue;
            if (first && !rows.empty() && !rows.back().separator) {
                rows.push_back({.caption = {}, .shortcut = {}, .separator = true});
                menu_actions_.emplace_back();
            }
            first = false;
            rows.push_back({
                .caption = item.caption.empty() ? info->title : item.caption,
                .shortcut = ui::display_keys(
                    keymap_.shortcut_for(command, item.args, &contexts_).value_or("")),
            });
            menu_actions_.emplace_back([this, generation = plugin_generation_, id = plugin.id,
                                        local = item.command, args = item.args, target,
                                        open = item.open_document, path] {
                if (!plugin_owner_active(generation, id)) return;
                const auto invoke = [this, generation, id, local, args, target] {
                    if (!plugin_owner_active(generation, id)) return;
                    auto context = plugin_context();
                    if (!target.empty()) context.metadata.as_object()->set("target", target);
                    if (const auto status = plugins_->command(id, local, std::move(context), args);
                        !status)
                        report_problem(status.error().message);
                };
                if (open) {
                    host_->set_focus(group_->active());
                    open_file(fs::from_utf8(path), invoke);
                } else {
                    invoke();
                }
            });
        }
    }
}
}  // namespace b3ed::app
