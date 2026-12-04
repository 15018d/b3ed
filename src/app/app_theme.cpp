// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Применение темы атомарно на UI-потоке; загрузка и разбор — в ThemeService.
#include "app/editor_app.hpp"

namespace b3ed::app {
void EditorApp::reload_themes() {
    auto configured = settings_->get_string("color_theme");
    auto preview = color_preview_id_ == configured || ui::is_builtin_color_theme(color_preview_id_)
                       ? std::string{} : color_preview_id_;
    themes_->submit(
        std::move(configured),
        options_.settings_file ? options_.settings_file->parent_path() : std::filesystem::path{},
        settings_->get_string("icon_theme"), std::round(fonts_.size_px()),
        settings_->get("icon_theme_overrides"), plugin_catalog_,
        font_catalog_requested_ && !font_families_, std::move(preview));
}
void EditorApp::apply_color_theme(const ui::EditorTheme& colors) {
    theme_ = colors;
    for (auto* view : all_views()) view->view().set_theme(theme_);
#if B3ED_WITH_TOOLS
    if (terminal_session_) terminal_session_->set_palette(theme_.terminal);
#endif
    force_redraw_ = true;
}

void EditorApp::update_color_theme_preview() {
    auto id = settings_dialog_->color_theme_preview();
    if (quick_->is_open() && quick_->name() == "color_theme" && quick_->item_count() > 0)
        id = quick_->item(quick_->selected()).id;

    const auto configured = settings_->get_string("color_theme");
    if (id == configured) id.clear();
    if (id == color_preview_id_) return;

    // Enter уже записал настройку, поэтому принятую тему показываем без промежуточного кадра.
    if (color_preview_applied_ && color_preview_id_ == configured) configured_theme_ = theme_;
    color_preview_id_ = std::move(id);
    color_preview_applied_ = ui::is_builtin_color_theme(color_preview_id_);
    if (color_preview_id_.empty()) {
        apply_color_theme(configured_theme_);
    } else if (color_preview_applied_) {
        apply_color_theme(ui::builtin_color_theme(color_preview_id_).colors);
    } else {
        reload_themes();
    }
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
    if (overlay_name() == "color_theme" || overlay_name() == "icon_theme") {
        const auto selected = quick_->item_count() ? quick_->item(quick_->selected()).id : std::string{};
        quick_->refresh();
        quick_->select_item(selected);
    }
    if (ready->theme)
        configured_theme_ = ready->theme->colors;
    else
        report_problem(ready->theme.error().message);

    if (color_preview_id_.empty()) {
        if (ready->theme) apply_color_theme(configured_theme_);
    } else if (ready->preview && ready->preview->id == color_preview_id_) {
        color_preview_applied_ = ready->preview->theme.has_value();
        if (color_preview_applied_)
            apply_color_theme(ready->preview->theme->colors);
        else {
            apply_color_theme(configured_theme_);
            report_problem(ready->preview->theme.error().message);
        }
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
    spec.placeholder = "Color theme (↑/↓ preview, Enter to save)";
    spec.items = [this](std::string_view query) {
        std::vector<ui::QuickItem> items;
        const auto current = settings_->get_string("color_theme");
        items.reserve(theme_choices_.size() + 1);
        for (const auto& choice : theme_choices_)
            items.push_back({.id = choice.id, .label = choice.label,
                             .hint = current == choice.id ? "current" : "",});
        if (std::ranges::find(items, current, &ui::QuickItem::id) == items.end())
            items.push_back({.id = current, .label = current, .hint = "current"});
        ui::fuzzy_filter(items, query);
        return items;
    };
    spec.on_accept = [this](const ui::QuickItem* item, std::string_view) {
        if (item) write_setting("color_theme", item->id);
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
    quick_->select_item(settings_->get_string("color_theme"));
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
