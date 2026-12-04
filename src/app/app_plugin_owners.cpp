// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Срок жизни вкладов в хост: остановка владельца отменяет также отложенные действия.
#include "app/editor_app.hpp"

namespace b3ed::app {
bool EditorApp::plugin_owner_active(std::uint64_t generation, std::string_view owner) const {
    return generation == plugin_generation_ && plugin_owners_.contains(owner);
}

void EditorApp::release_plugin_contributions(std::string owner) {
    if (plugin_owners_.erase(owner) == 0) return;
    const std::string command_owner = "plugin:" + owner;
    const auto cancelled = std::erase_if(disk_actions_, [&](const auto& action) {
        return action.owner == command_owner;
    });
    registry_.remove_owner(command_owner);
    if (menu_open_ || context_menu_) close_overlay();
    cancel_plugin_pick("stopped", false, false, owner);
    if (completion_ && completion_->from_plugin &&
        (completion_->plugin == owner || (completion_->plugin.empty() && plugin_owners_.empty())))
        completion_close();
    clear_plugin_panels(owner);
    plugin_decorations_.remove_owner(owner);
    if (quick_->is_open() && quick_->name() == "command_palette") quick_->refresh();
    B3ED_DEBUG("plugin owner released: {} pending_actions={}", owner, cancelled);
    force_redraw_ = true;
}
}  // namespace b3ed::app
