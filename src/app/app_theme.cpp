// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Применение темы атомарно на UI-потоке; загрузка и разбор — в ThemeService.
#include "app/editor_app.hpp"

namespace b3ed::app {
void EditorApp::reload_color_theme() {
    themes_->submit(settings_->get_string("color_theme"),
                    options_.settings_file ? options_.settings_file->parent_path() : std::filesystem::path{});
}
void EditorApp::poll_color_theme() {
    auto ready = themes_->take();
    if (!ready) return;
    theme_choices_ = std::move(ready->choices);
    if (overlay_name() == "color_theme") quick_->refresh();
    if (!ready->theme) {
        report_problem(ready->theme.error().message);
        return;
    }
    theme_ = ready->theme->colors;
    for (auto* view : all_views()) view->view().set_theme(theme_);
    if (terminal_session_) terminal_session_->set_palette(theme_.terminal);
    force_redraw_ = true;
}
void EditorApp::select_color_theme() {
    reload_color_theme();
    ui::QuickPanelSpec spec;
    spec.name = "color_theme";
    spec.placeholder = "Color theme";
    spec.items = [this](std::string_view query) {
        std::vector<ui::QuickItem> items;
        items.reserve(theme_choices_.size());
        for (const auto& choice : theme_choices_)
            items.push_back({.id = choice.id, .label = choice.label,
                             .hint = settings_->get_string("color_theme") == choice.id ? "current" : "",});
        ui::fuzzy_filter(items, query);
        return items;
    };
    spec.on_accept = [this](const ui::QuickItem* item, std::string_view) {
        if (item) write_setting("color_theme", item->id);
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
}
void EditorApp::open_color_theme() {
    const auto id = settings_->get_string("color_theme");
    if (id == "dark" || id == "light") {
        open_text_view("Color Theme — " + id, ui::builtin_color_theme_text(id));
        return;
    }
    open_config_file(color_theme_path(id,
        options_.settings_file ? options_.settings_file->parent_path() : std::filesystem::path{}),
        ui::builtin_color_theme_text("dark"));
}
}  // namespace b3ed::app
