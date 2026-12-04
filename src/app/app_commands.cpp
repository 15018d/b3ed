// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/editor_app.hpp"
#include "ui/file_icon_painter.hpp"

namespace b3ed::app {

// Имена и заголовки — в ui/app_commands.hpp: по ним проверяются кеймап, меню и палитра.
std::string_view EditorApp::app_command_title(std::string_view name) {
#define B3ED_TITLE(id, n, t) \
    if (name == (n)) return std::string_view(t);
    B3ED_APP_COMMANDS(B3ED_TITLE)
#undef B3ED_TITLE
    return {};
}

void EditorApp::add_command_with_args(std::string_view name, bool requires_args,
                                      commands::Handler fn) {
    const auto st = registry_.add(
        {std::string(name), std::string(app_command_title(name)), requires_args}, std::move(fn));
    B3ED_VERIFY_MSG(st.has_value(), "app command registered twice");
}

void EditorApp::register_app_commands() {
#if B3ED_WITH_TOOLS
    register_terminal_commands();
#endif
    register_find_commands();
    register_file_commands();
    register_view_commands();
    register_preference_commands();
    register_overlay_commands();
#if B3ED_WITH_TOOLS
    register_sidebar_commands();
    register_file_ops_commands();
    register_git_commands();
    register_lsp_commands();
#endif
    register_completion_commands();
    // Все имена из списка должны получить обработчик (проверка при старте).
#define B3ED_CHECK(id, n, t) \
    B3ED_VERIFY_MSG(registry_.find(n) != nullptr, "app command without a handler: " n);
    B3ED_APP_COMMANDS(B3ED_CHECK)
#undef B3ED_CHECK
}

void EditorApp::register_file_commands() {
    add_command("welcome.next", [this] {
        host_->set_focus(group_);
        group_->move_start_selection(1);
    });
    add_command("welcome.previous", [this] {
        host_->set_focus(group_);
        group_->move_start_selection(-1);
    });
    add_command("welcome.activate", [this] { group_->accept_start_action(); });
    add_command("app.new_file", [this] { new_file(); });
    add_command("app.open_file", [this] { show_file_dialog(ui::PathPickerMode::kOpenFile); });
#if B3ED_WITH_TOOLS
    add_command("app.open_folder", [this] { show_file_dialog(ui::PathPickerMode::kOpenFolder); });
    add_command("app.close_folder", [this] { close_folder(); });
#endif
    add_command("app.goto_file", [this] { open_goto_file(""); });
    add_command("app.goto_line", [this] { open_goto_file(":"); });
#if B3ED_WITH_TOOLS
    add_command("app.goto_symbol", [this] { open_goto_symbol(); });
#endif
    add_command("app.navigate_back", [this] { navigate_history(false); });
    add_command("app.navigate_forward", [this] { navigate_history(true); });
    add_command("app.cancel_navigation", [this] { cancel_navigation(); });
    add_command("app.compare_with_disk", [this] { compare_with_disk(active_buffer()); });
    add_command("app.revert_file", [this] { revert_file(); });
#if B3ED_WITH_TOOLS
    add_command("app.set_syntax", [this] { open_set_syntax(); });
#endif
    add_command("app.set_line_ending", [this] { open_set_line_ending(); });
    add_command("app.save", [this] { save(); });
    add_command("app.save_as", [this] { save_as(); });
    add_command("app.save_all", [this] { save_all(); });
    add_command("app.toggle_auto_save", [this] { toggle_auto_save(); });
    add_command("app.close_file", [this] {
        if (ui::EditorWidget* e = group_->active()) close_view(*e);
    });
    add_command("app.close_all", [this] { close_all(); });
    add_command("app.reopen_closed_file", [this] {
        if (auto path = workspace_.pop_closed()) {
            open_file(*path);
        } else {
            set_status("No recently closed files", false);
        }
    });
    add_command("app.quit", [this] { request_quit(); });
    // ---- вкладки
    add_command("app.next_file", [this] { group_->cycle(1); });
    add_command("app.previous_file", [this] { group_->cycle(-1); });
    add_command_with_args("app.select_file", true, [this](const json::Object& args) -> Status {
        const json::Value* index = args.find("index");
        if (!index || !index->as_integer() || *index->as_integer() < 0)
            return Error{0, R"(app.select_file: "index" (non-negative integer) is required)"};
        group_->activate_index(
            static_cast<std::size_t>(*index->as_integer()));  // нет такой — ничего
        return {};
    });
}

void EditorApp::register_view_commands() {
    add_command("app.command_palette",
                [this] { quick_->is_open() && quick_->name() != "plugin_quick_pick" ? close_overlay() : open_command_palette(); });
#if B3ED_WITH_TOOLS
    add_command("app.toggle_sidebar", [this] {
        const bool show = !layout_->sidebar_visible();
        if (!show && host_->focus() == &layout_->sidebar()) host_->set_focus(group_->active());
        layout_->set_sidebar_visible(show);
    });
    add_command("app.focus_sidebar", [this] { focus_sidebar(); });
#endif
    add_command("app.cancel_tab_drag", [this] { cancel_tab_drag(); });
#if B3ED_WITH_TOOLS
    add_command("app.refresh_folder", [this] {
        if (project_) project_->refresh();
        index_dirty_ = true;
    });
    add_command("app.reveal_in_sidebar", [this] { reveal_in_sidebar(); });
#endif
    add_command("app.split_right", [this] { split_active(ui::SplitDirection::kRight); });
    add_command("app.split_down", [this] { split_active(ui::SplitDirection::kDown); });
    add_command_with_args("app.focus_group", true, [this](const json::Object& args) -> Status {
        if (const auto dir = parse_direction(args)) {
            focus_group(split_->neighbor(*group_, *dir));
            return {};
        }
        const json::Value* index = args.find("index");
        if (!index || !index->as_integer() || *index->as_integer() < 0)
            return Error{
                0,
                R"(app.focus_group: "index" (non-negative integer) or "direction" ("left", "right", "up", "down") is required)"};
        const auto groups = split_->groups();
        const auto i = static_cast<std::size_t>(*index->as_integer());
        if (i < groups.size()) focus_group(groups[i]);
        return {};
    });
    add_command_with_args("app.move_file_to_group", true, [this](const json::Object& args) -> Status {
        const auto dir = parse_direction(args);
        if (!dir)
            return Error{
                0,
                R"(app.move_file_to_group: "direction" ("left", "right", "up", "down") is required)"};
        move_view(*dir);
        return {};
    });
    add_command("app.join_groups", [this] { join_groups(); });
    add_command("app.equalize_groups", [this] { split_->equalize(); });
    add_command("app.toggle_menu_bar", [this] {
        write_setting("menu_bar", json::Value(!settings_->get_bool("menu_bar")));
    });
    add_command_with_args("app.open_menu", false, [this](const json::Object& args) -> Status {
        std::size_t index = 0;
        if (const json::Value* id = args.find("id")) {
            const std::string* name = id->as_string();
            const auto it =
                name ? std::ranges::find(menus_, *name, &ui::MenuItem::id) : menus_.end();
            if (it == menus_.end())
                return Error{
                    0, std::format("app.open_menu: no menu {}", json::write(*id, {.indent = 0}))};
            index = static_cast<std::size_t>(it - menus_.begin());
        }
        if (menus_.empty()) return {};
        open_menu(index, true);
        return {};
    });
    add_command("app.zoom_in", [this] { zoom(1); });
    add_command("app.zoom_out", [this] { zoom(-1); });
    add_command("app.zoom_reset", [this] { zoom(0); });
}

void EditorApp::register_preference_commands() {
    add_command("plugins.reload", [this] { reload_plugins(); });
    add_command("plugins.cancel_tasks", [this] { cancel_plugin_form_actions(); if (plugins_) plugins_->cancel_tasks(); plugin_changes_.clear(); set_status("Plugin tasks cancelled", false); });
    add_command("plugins.show_log", [this] { show_plugin_log(); });
    add_command("plugins.show_panel", [this] { select_plugin_panel(); });
    add_command("plugins.hide_panel", [this] {
        hide_plugin_panel(document_panel_focused() || (!layout_->output_panel().visible() &&
                                                       layout_->document_panel().visible()));
    });
    add_command("plugins.close_panel", [this] {
        close_plugin_panel(document_panel_focused() || (!layout_->output_panel().visible() &&
                                                        layout_->document_panel().visible()));
    });
    add_command("plugins.form_next", [this] { if (auto* form = layout_->output_panel().form(); form && layout_->output_panel().visible() && !overlay_open()) form->move_focus(1); });
    add_command("plugins.form_previous", [this] { if (auto* form = layout_->output_panel().form(); form && layout_->output_panel().visible() && !overlay_open()) form->move_focus(-1); });
    add_command("plugins.form_accept", [this] { if (auto* form = layout_->output_panel().form(); form && layout_->output_panel().visible() && !overlay_open()) form->accept(); });
    for (const auto& [name, action] :
         std::initializer_list<std::pair<std::string_view, ui::DocumentView::Action>>{
             {"plugins.view_previous", ui::DocumentView::Action::Previous},
             {"plugins.view_next", ui::DocumentView::Action::Next},
             {"plugins.view_activate", ui::DocumentView::Action::Activate},
             {"plugins.view_focus_next", ui::DocumentView::Action::FocusNext},
             {"plugins.view_page_up", ui::DocumentView::Action::PageUp},
             {"plugins.view_page_down", ui::DocumentView::Action::PageDown},
             {"plugins.view_start", ui::DocumentView::Action::Start},
             {"plugins.view_end", ui::DocumentView::Action::End},
             {"plugins.view_copy", ui::DocumentView::Action::Copy},
             {"plugins.view_select_all", ui::DocumentView::Action::SelectAll},
         })
        add_command(name, [this, action] {
            auto* view = layout_->document_panel().document_view();
            if (view && layout_->document_panel().visible() && !overlay_open() &&
                host_->focus() == view)
                view->perform(action);
        });
    add_command("plugins.form_editor", [this] { host_->set_focus(group_->active()); });
    add_command("app.select_icon_theme", [this] { select_icon_theme(); });
    add_command("app.open_icon_theme", [this] { open_icon_theme(); });
    add_command("app.open_icon_font_license", [this] {
        open_text_view("File Icon Font License", ui::builtin_icon_font_license());
    });
    add_command("app.select_color_theme", [this] { select_color_theme(); });
    add_command("app.open_color_theme", [this] { open_color_theme(); });
    add_command_with_args("app.open_settings", false, [this](const json::Object& args) -> Status {
        const auto* category = args.find("category");
        if (category && !category->as_string()) return Error{0, "Settings category must be a string"};
        open_settings(category ? *category->as_string() : std::string_view{});
        return {};
    });
    add_command("settings.next", [this] {
        if (settings_dialog_->visible()) settings_dialog_->move_setting(1);
    });
    add_command("settings.previous", [this] {
        if (settings_dialog_->visible()) settings_dialog_->move_setting(-1);
    });
    add_command("settings.search", [this] {
        if (settings_dialog_->visible()) settings_dialog_->focus_search();
    });
    add_command("settings.modified", [this] {
        if (settings_dialog_->visible()) settings_dialog_->toggle_modified();
    });
    add_command("settings.open_choices", [this] {
        if (settings_dialog_->visible()) settings_dialog_->open_choices();
    });
    add_command("settings.next_category", [this] { if (settings_dialog_->visible()) settings_dialog_->move_category(1); });
    add_command("settings.previous_category", [this] { if (settings_dialog_->visible()) settings_dialog_->move_category(-1); });
    add_command("settings.toggle_details", [this] {
        if (settings_dialog_->visible()) settings_dialog_->toggle_details();
    });
    add_command("settings.open_project_source", [this] {
        if (settings_dialog_->visible()) settings_dialog_->open_project_source();
    });
    add_command("settings.reset", [this] { if (settings_dialog_->visible()) settings_dialog_->use_default(); });
    add_command("app.open_settings_file", [this] {
        open_config_file(options_.settings_file,
                         "// b3ed settings: see Preferences > Settings — Default.\n{\n}\n");
    });
#if B3ED_WITH_TOOLS
    add_command("app.open_project_settings", [this] {
        if (!project_) {
            set_status(
                std::format(
                    "No folder open: project settings live in <folder>/.b3ed/settings.json ({})",
                    key_hint("app.open_folder")),
                true);
            return;
        }
        open_config_file(
            project_settings_file(),
            "// Project settings: override your settings.json for this folder,\n"
            "// including language sections like \"[cpp]\": { \"tab_size\": 2 }.\n{\n}\n");
    });
#endif
    add_command("app.open_default_settings", [this] {
        open_text_view("Default Settings", settings_->schema().default_settings_text());
    });
    add_command("app.open_keybindings", [this] {
        open_config_file(keybindings_file(),
                         "// b3ed key bindings: see Preferences > Key Bindings — Default.\n[\n]\n");
    });
    add_command("app.open_default_keybindings",
                [this] { open_text_view("Default Key Bindings", ui::default_keybindings_text()); });
    add_command("app.open_menu_file", [this] {
        open_config_file(
            menu_file(),
            "// b3ed menu additions: items with an existing \"id\" are appended to that menu.\n"
            "// [ { \"id\": \"file\", \"children\": [ { \"command\": \"app.close_folder\" } ] } "
            "]\n[\n]\n");
    });
    add_command("app.reload_config", [this] { reload_config(true); });
    add_command("app.about", [this] {
        set_status("b3ed " B3ED_VERSION
                   " — be free editor. GPL-3.0-or-later. No telemetry, no network, no ads.",
                   false);
    });
}

void EditorApp::register_overlay_commands() {
    add_command("overlay.select_next", [this] { overlay_move(1); });
    add_command("overlay.select_previous", [this] { overlay_move(-1); });
    add_command("overlay.page_down", [this] { overlay_page(1); });
    add_command("overlay.page_up", [this] { overlay_page(-1); });
    add_command("overlay.accept", [this] { overlay_accept(); });
    add_command("overlay.complete", [this] {
        if (quick_->is_open()) (void)quick_->complete();
    });
    add_command("overlay.cancel", [this] {
        if (settings_dialog_->visible() && settings_dialog_->cancel()) return;
        close_overlay(plugin_depth_ == 0);
    });
    add_command("menu.next", [this] { step_menu(1); });
    add_command("menu.previous", [this] { step_menu(-1); });
}

bool EditorApp::overlay_open() const {
    return settings_dialog_->visible() || quick_->is_open() || menu_open_.has_value() || context_menu_.has_value();
}

void EditorApp::close_overlay(bool user_cancel) {
    menu_actions_.clear();
    if (settings_dialog_->visible()) {
        if (focus_before_blur_ == settings_dialog_.get()) focus_before_blur_ = focus_before_settings_;
        settings_dialog_->close();
        host_->hide_overlay();
        host_->set_focus(focus_before_settings_ ? focus_before_settings_ : group_->active());
        focus_before_settings_ = nullptr;
    }
    if (context_menu_) {
        context_menu_.reset();
        popup_->set_visible(false);
        host_->hide_overlay();
        host_->set_focus(focus_before_menu_ ? focus_before_menu_ : group_->active());
        focus_before_menu_ = nullptr;
    }
    if (menu_open_) {
        menu_open_.reset();
        layout_->menu_bar().set_open(std::nullopt);
        popup_->set_visible(false);
        host_->hide_overlay();
        host_->set_focus(focus_before_menu_ ? focus_before_menu_ : group_->active());
        focus_before_menu_ = nullptr;
    }
    if (quick_->is_open()) {
#if B3ED_WITH_TOOLS
        symbol_picker_.reset();
#endif
        quick_->close();
        host_->hide_overlay();
        host_->set_focus(focus_after_quick_ ? focus_after_quick_ : group_->active());
        focus_after_quick_ = nullptr;
        cancel_plugin_pick(user_cancel ? "cancelled" : "replaced", true, user_cancel);
    }
}

// После закрытия оверлея: выбранная команда/файл (действие отложено, чтобы выполниться
// на вкладке, а не в поле ввода панели).
void EditorApp::defer(std::function<void()> action) {
    after_close_ = std::move(action);
}

void EditorApp::run_deferred() {
    if (auto action = std::exchange(after_close_, nullptr)) action();
}

void EditorApp::overlay_move(int delta) {
    if (settings_dialog_->visible()) {
        settings_dialog_->move_selection(delta);
    } else if (menu_open_ || context_menu_) {
        popup_->move_selection(delta);
    } else if (quick_->is_open()) {
        quick_->move_selection(delta);
    }
}

void EditorApp::overlay_page(int dir) {
    if (settings_dialog_->visible())
        settings_dialog_->move_page(dir);
    else if (quick_->is_open())
        quick_->move_page(dir);
}

void EditorApp::overlay_accept() {
    if (settings_dialog_->visible()) {
        settings_dialog_->accept();
        return;
    }
    if (menu_open_ || context_menu_) {
        activate_menu_item();
        return;
    }
    if (!quick_->is_open()) return;
    if (quick_->accept() == ui::QuickAccept::kClose) {
        close_overlay();
        run_deferred();
    }
}

void EditorApp::show_quick_panel(ui::QuickPanelSpec spec) {
    cancel_plugin_pick("replaced");
    if (menu_open_ || settings_dialog_->visible()) close_overlay();
    // Вернуть фокус туда, где был (вкладка или боковая панель).
    if (!quick_->is_open()) focus_after_quick_ = host_->focus();
    quick_->open(std::move(spec));
    quick_->place(host_->root().bounds());
    host_->show_overlay(*quick_, [this](const platform::MouseButtonEvent&) {
        close_overlay(true);
        return true;
    });
    host_->set_focus(&quick_->input());
}

// ---- палитра команд
void EditorApp::open_command_palette() {
    ui::QuickPanelSpec spec;
    spec.name = "command_palette";
    spec.placeholder = "Type a command";
    spec.empty_text = "No matching commands";
    spec.items = [this](std::string_view query) {
        std::vector<ui::QuickItem> items;
        for (const commands::CommandInfo* info : registry_.all()) {
            const std::string_view n = info->name;
            if (info->requires_args || n.starts_with("overlay.") || n.starts_with("menu.") ||
                n.starts_with("sidebar.") || n.starts_with("welcome.") || n.starts_with("settings.") || n == "app.command_palette" || n == "app.open_menu")
                continue;
            items.push_back({.id = info->name, .label = info->title.empty() ? info->name : info->title});
        }
        // Недавние — первыми (при пустом запросе), остальные — по заголовку.
        const auto rank = [&](const ui::QuickItem& it) {
            const auto pos = std::ranges::find(recent_commands_, it.id);
            return static_cast<std::size_t>(pos - recent_commands_.begin());
        };
        std::ranges::stable_sort(items, [&](const ui::QuickItem& a, const ui::QuickItem& b) {
            const std::size_t ra = query.empty() ? rank(a) : 0;
            const std::size_t rb = query.empty() ? rank(b) : 0;
            return ra != rb ? ra < rb : a.label < b.label;
        });
        ui::fuzzy_filter(items, query);
        // Подсказки нужны только подходящим командам. Контекст проверяем заново:
        // кеш готового сочетания устаревает при смене фокуса и состояния редактора.
        for (auto& item : items)
            item.hint = ui::display_keys(keymap_.shortcut_for(item.id, {}, &contexts_).value_or(""));
        return items;
    };
    spec.on_accept = [this](const ui::QuickItem* item, std::string_view) {
        if (item) {
            std::erase(recent_commands_, item->id);
            recent_commands_.insert(recent_commands_.begin(), item->id);
            if (recent_commands_.size() > kMaxRecentCommands)
                recent_commands_.resize(kMaxRecentCommands);
            defer([this, name = item->id] { execute(name); });
        }
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
}

// ---- меню
void EditorApp::load_menu() {
    std::vector<ui::MenuItem> menus;
    std::vector<std::string> diags;
    if (auto st = ui::load_menu_json(ui::default_menu_text(), "default_menu.json", &registry_,
                                     &contexts_, menus, diags);
        !st)
        diags.push_back(st.error().message);
    for (const auto& d : diags) B3ED_ERROR("{}", d);  // ошибка во встроенном файле — баг сборки
    diags.clear();
    if (const auto file = menu_file()) {
        std::error_code ec;
        if (std::filesystem::exists(*file, ec)) {
            auto text = fs::read_file(*file);
            const Status st = text ? ui::load_menu_json(*text, fs::to_utf8(*file), &registry_,
                                                        &contexts_, menus, diags)
                                   : Status(text.error());
            if (!st) report_problem(st.error().message);
        }
    }
    for (const auto& d : diags) B3ED_WARN("{}", d);
    if (!diags.empty())
        report_problem(diags.front() +
                       (diags.size() > 1 ? std::format(" (+{} more)", diags.size() - 1) : ""));
    if (menu_open_ || context_menu_) close_overlay();
    // Меню "context.*" — контекстные (правая кнопка), в полосе меню их нет.
    context_menus_.clear();
    std::erase_if(menus, [&](ui::MenuItem& m) {
        if (!m.id.starts_with("context.")) return false;
        context_menus_.push_back(std::move(m));
        return true;
    });
    menus_ = std::move(menus);
    refresh_menu_bar();
}

void EditorApp::refresh_menu_bar() {
    if (menu_open_) close_overlay();
    menu_bar_indices_ = ui::menu_bar_indices(menus_, *settings_);
    std::vector<std::string> captions;
    captions.reserve(menu_bar_indices_.size());
    for (const auto i : menu_bar_indices_) captions.push_back(menus_[i].caption);
    layout_->menu_bar().set_captions(std::move(captions));
}

// contexts — показать и условные сочетания, действующие сейчас (контекстное меню).
std::vector<ui::MenuRow> EditorApp::menu_rows(const ui::MenuItem& menu,
                                              const ui::ContextProvider* contexts) {
    menu_actions_.clear();
    std::vector<ui::MenuRow> rows;
    for (const ui::MenuItem& item : menu.children) {
        menu_actions_.emplace_back(
            [this, command = item.command, args = item.args] { execute(command, args); });
        if (item.separator) {
            rows.push_back({.caption = {}, .shortcut = {}, .separator = true});
            continue;
        }
        const commands::CommandInfo* info = registry_.find(item.command);
        std::string caption = item.caption;
        if (caption.empty()) caption = info ? info->title : item.command;
        rows.push_back(
            {.caption = std::move(caption),
             .shortcut = ui::display_keys(
                 keymap_.shortcut_for(item.command, item.args, contexts).value_or("")),
             .separator = false,
             .checkbox = item.is_checkbox,
             .checked = item.is_checkbox && ui::conditions_hold(item.checkbox, &contexts_)});
    }
    append_plugin_menu(menu.id, rows);
    return rows;
}

void EditorApp::place_menu_popup() {
    const render::Rect window = host_->root().bounds();
    const ui::MenuBar& bar = layout_->menu_bar();
    const auto found = std::ranges::find(menu_bar_indices_, menu_open_.value_or(menus_.size()));
    // Меню скрыто (Alt+F при выключенной полосе) — выпадает из левого верхнего угла.
    const render::Rect anchor =
        bar.visible() && found != menu_bar_indices_.end()
            ? bar.caption_rect(static_cast<std::size_t>(found - menu_bar_indices_.begin()))
            : render::Rect{0, 0, 0, 0};
    popup_->place(anchor, window);
}

void EditorApp::open_menu(std::size_t index, bool select_first) {
    if (index >= menus_.size()) return;
    if (quick_->is_open() || settings_dialog_->visible() || context_menu_) close_overlay();
    if (!menu_open_) {
        focus_before_menu_ = host_->focus();
        host_->set_focus(nullptr);  // набор текста при открытом меню не попадает в редактор
    }
    menu_open_ = index;
    popup_->set_rows(menu_rows(menus_[index], &contexts_));
    place_menu_popup();
    if (select_first) popup_->select_first();
    const auto found = std::ranges::find(menu_bar_indices_, index);
    layout_->menu_bar().set_open(found == menu_bar_indices_.end()
        ? std::nullopt : std::optional(static_cast<std::size_t>(found - menu_bar_indices_.begin())));
    popup_->set_visible(true);
    host_->show_overlay(*popup_, [this](const platform::MouseButtonEvent& e) {
        // Щелчок по заголовку открытого меню — просто закрыть; по другому — закрыть
        // и пропустить щелчок (откроется то меню).
        const ui::MenuBar& bar = layout_->menu_bar();
        const auto caption = bar.caption_at(e.x, e.y);
        const bool same = bar.visible() && caption && menu_bar_indices_[*caption] == menu_open_;
        close_overlay();
        return same || !bar.visible() || !bar.caption_at(e.x, e.y);
    });
}

void EditorApp::step_menu(int delta) {
    if (!menu_open_ || menu_bar_indices_.empty()) return;
    const auto found = std::ranges::find(menu_bar_indices_, *menu_open_);
    const auto current = found == menu_bar_indices_.end() ? 0LL : static_cast<long long>(found - menu_bar_indices_.begin());
    const auto n = static_cast<long long>(menu_bar_indices_.size());
    open_menu(
        menu_bar_indices_[static_cast<std::size_t>((((current + delta) % n) + n) % n)],
        true);
}

void EditorApp::activate_menu_item() {
    const auto selected = popup_->selected();
    if ((!menu_open_ && !context_menu_) || !selected || *selected >= menu_actions_.size()) return;
    const auto action = menu_actions_[*selected];
    close_overlay();
    if (action) action();
}

// Контекстное меню ("context.<имя>" из меню JSON) у точки окна.
void EditorApp::open_context_menu(std::string_view id, float x, float y) {
    const auto it = std::ranges::find(context_menus_, id, &ui::MenuItem::id);
    if (it == context_menus_.end()) return;
    if (overlay_open()) close_overlay();
    auto rows = menu_rows(*it, &contexts_);  // пока фокус там, откуда меню вызвали
    if (rows.empty()) return;
    popup_->set_rows(std::move(rows));
    focus_before_menu_ = host_->focus();
    host_->set_focus(nullptr);
    context_menu_ = static_cast<std::size_t>(it - context_menus_.begin());
    popup_->place({x, y, 0, 0}, host_->root().bounds());
    popup_->select_first();
    popup_->set_visible(true);
    host_->show_overlay(*popup_, [this](const platform::MouseButtonEvent&) {
        close_overlay();
        return true;
    });
}

}  // namespace b3ed::app
