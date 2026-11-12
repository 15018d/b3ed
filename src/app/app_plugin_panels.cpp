// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Адаптер между проверенными сообщениями и нижней текстовой панелью.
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
    const auto* old = panel.editor();
    const bool blur = old && focus_before_blur_ == old;
    const bool menu = old && focus_before_menu_ == old;
    const bool quick = old && focus_after_quick_ == old;
    if (!data) {
        hide_plugin_panel(); panel.clear(); active_plugin_panel_.reset(); displayed_plugin_panel_.reset(); return;
    }
    panel.set_content(data->owner + ": " + data->title, data->text, displayed_plugin_panel_ != active_plugin_panel_);
    displayed_plugin_panel_ = active_plugin_panel_;
    if (blur) focus_before_blur_ = panel.editor();
    if (menu) focus_before_menu_ = panel.editor();
    if (quick) focus_after_quick_ = panel.editor();
}
void EditorApp::show_plugin_panel(const plugins::PanelStore::Key& key, bool focus) {
    if (!plugin_panels_.find(key)) return;
    if (!focus && layout_->terminal().visible()) return;
    if (!focus && host_->focus() && host_->focus()->is_within(layout_->output_panel()) && active_plugin_panel_ != key) return;
    active_plugin_panel_ = key;
    terminal_hide();
    for (auto** saved : {&focus_before_blur_, &focus_before_menu_, &focus_after_quick_})
        if (*saved == &layout_->terminal()) *saved = group_->active();
    refresh_plugin_panel(); layout_->set_output_panel_visible(true);
    if (focus) { close_popups(); host_->set_focus(layout_->output_panel().editor()); }
}
void EditorApp::apply_plugin_panels(const plugins::Update& source, std::span<const plugins::PanelOperation> operations) {
    const bool present = !overlay_open() && plugin_ui_context_error(source).empty();
    const auto status = plugin_panels_.apply(source.plugin, operations);
    if (!status) { plugin_log(source.plugin + ": " + status.error().message, true); return; }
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
    if (owner.empty()) plugin_panels_.clear();
    else plugin_panels_.remove_owner(owner);
    if (quick_->is_open() && quick_->name() == "plugin_panels") quick_->refresh();
    if (!active_plugin_panel_ || !plugin_panels_.find(*active_plugin_panel_)) refresh_plugin_panel();
}
void EditorApp::close_plugin_panel() {
    if (!active_plugin_panel_) return;
    plugins::PanelOperation op; op.id = active_plugin_panel_->second; op.close = true;
    const auto status = plugin_panels_.apply(active_plugin_panel_->first, std::span(&op, 1));
    if (!status) { report_problem(status.error().message); return; }
    refresh_plugin_panel();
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
