// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Применение темы атомарно на UI-потоке; загрузка и разбор — в ThemeService.
#include "app/editor_app.hpp"

namespace b3ed::app {
void EditorApp::reload_themes() {
    themes_->submit(
        settings_->get_string("color_theme"),
        options_.settings_file ? options_.settings_file->parent_path() : std::filesystem::path{},
        settings_->get_string("icon_theme"), std::round(fonts_.size_px()),
        settings_->get("icon_theme_overrides"), plugin_catalog_,
        font_catalog_requested_ && !font_families_);
}
void EditorApp::poll_themes() {
    auto ready = themes_->take();
    if (!ready) return;
    if (ready->uses_plugins && ready->plugins != plugin_catalog_) return;
    theme_choices_ = std::move(ready->choices);
    icon_theme_choices_ = std::move(ready->icon_choices);
    if (ready->fonts) {
        if (*ready->fonts) {
            font_families_ = std::move(**ready->fonts);
        } else {
            report_problem(ready->fonts->error().message);
            font_families_.emplace();
        }
    }
    if (settings_dialog_->visible()) settings_dialog_->refresh_choices();
    for (const auto& warning : ready->warnings) report_problem(warning);
    if (overlay_name() == "color_theme" || overlay_name() == "icon_theme") quick_->refresh();
    if (!ready->theme) {
        report_problem(ready->theme.error().message);
    } else {
        theme_ = ready->theme->colors;
        for (auto* view : all_views()) view->view().set_theme(theme_);
        if (terminal_session_) terminal_session_->set_palette(theme_.terminal);
    }
    if (!ready->icons) {
        report_problem(ready->icons.error().message);
    } else {
        if (!ready->icons->warnings.empty()) {
            const auto& warnings = ready->icons->warnings;
            report_problem(warnings.front() + (warnings.size() > 1 ? std::format(" (+{} more)", warnings.size() - 1) : ""));
        }
        icon_theme_ = std::move(*ready->icons);
        sidebar_key_ = {};
    }
    force_redraw_ = true;
}
void EditorApp::select_color_theme() {
    reload_themes();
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
    if (ui::is_builtin_color_theme(id)) {
        open_text_view("Color Theme — " + id, ui::builtin_color_theme_text(id));
        return;
    }
    const auto path = color_theme_path(id,
        options_.settings_file ? options_.settings_file->parent_path() : std::filesystem::path{}, plugin_catalog_.get());
    if (id.starts_with("plugin:")) {
        if (path) open_file(*path);
        else set_status("Plugin color theme is unavailable", true);
    } else { open_config_file(path, ui::builtin_color_theme_text("dark")); }
}
void EditorApp::select_icon_theme() {
    reload_themes();
    ui::QuickPanelSpec spec;
    spec.name = "icon_theme";
    spec.placeholder = "File icon theme";
    spec.items = [this](std::string_view query) {
        std::vector<ui::QuickItem> items;
        items.reserve(icon_theme_choices_.size());
        for (const auto& choice : icon_theme_choices_)
            items.push_back({.id = choice.id, .label = choice.label,
                             .hint = settings_->get_string("icon_theme") == choice.id ? "current" : "",});
        ui::fuzzy_filter(items, query);
        return items;
    };
    spec.on_accept = [this](const ui::QuickItem* item, std::string_view) {
        if (item) write_setting("icon_theme", item->id);
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
}
void EditorApp::open_icon_theme() {
    const auto id = settings_->get_string("icon_theme");
    if (id == "builtin" || id == "none") {
        open_text_view("File Icon Theme — Builtin", ui::builtin_icon_theme_text());
        return;
    }
    const auto path = icon_theme_path(id,
        options_.settings_file ? options_.settings_file->parent_path() : std::filesystem::path{}, plugin_catalog_.get());
    if (id.starts_with("plugin:")) {
        if (path) open_file(*path);
        else set_status("Plugin icon theme is unavailable", true);
    } else { open_config_file(path, ui::builtin_icon_theme_text()); }
}
}  // namespace b3ed::app
