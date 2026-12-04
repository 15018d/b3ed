// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/editor_app.hpp"

namespace b3ed::app {

void EditorApp::build_widgets() {
    auto root = std::make_unique<MainLayout>(measurer_, interface_measurer_, glyphs_, clipboard_);
    layout_ = root.get();
    split_ = &root->split();
    host_ = std::make_unique<ui::WidgetHost>(std::move(root));
    split_->on_group_created = [this](ui::EditorGroup& g) { configure_group(g); };
    group_ = split_->groups().front();
    configure_group(*group_);
#if B3ED_WITH_TOOLS
    layout_->terminal().on_hide = [this] { terminal_hide(); };
    layout_->terminal().on_close = [this] { terminal_close(); };
    layout_->terminal().on_restart = [this] { terminal_close(); terminal_open(); };
#endif
    layout_->status_bar().on_action = [this](ui::StatusBar::Action action) {
        switch (action) {
            case ui::StatusBar::Action::kLineEnding: open_set_line_ending(); break;
#if B3ED_WITH_TOOLS
            case ui::StatusBar::Action::kSyntax: open_set_syntax(); break;
#else
            case ui::StatusBar::Action::kSyntax:
#endif
            case ui::StatusBar::Action::kNone: break;
        }
    };

    quick_ = std::make_unique<ui::QuickPanel>(interface_measurer_, glyphs_, clipboard_);
    quick_->on_mouse_accept = [this] { pending_overlay_accept_ = true; };
    popup_ = std::make_unique<ui::MenuPopup>(interface_measurer_);
    popup_->on_activate = [this](std::size_t) { pending_overlay_accept_ = true; };
    settings_dialog_ = std::make_unique<ui::SettingsDialog>(*settings_, interface_measurer_, glyphs_, clipboard_);
    settings_dialog_->on_save = [this](std::string_view key, const json::Value& value) -> Status {
        if (!write_setting(key, value)) return Error{0, status_};
        return {};
    };
    settings_dialog_->on_close = [this] { close_overlay(); };
    settings_dialog_->on_open_project_source = [this] {
        close_overlay();
        execute("app.open_project_settings");
    };
    settings_dialog_->on_choices = [this](std::string_view key) {
        std::vector<ui::QuickItem> values;
        if (key == "font_face" || key == "ui_font_face") {
            if (key == "ui_font_face") {
                values.push_back(ui::setting_choice("sans-serif", "System sans-serif"));
                values.push_back(ui::setting_choice("editor", "Same as editor"));
            } else {
                values.push_back(ui::setting_choice("monospace", "System monospace"));
            }
            if (font_families_)
                for (const auto& family : *font_families_)
                    values.push_back(ui::setting_choice(family, family));
        } else {
            const auto& catalog = key == "icon_theme" ? icon_theme_choices_ : theme_choices_;
            for (const auto& choice : catalog)
                values.push_back(ui::setting_choice(choice.id, choice.label));
        }
        return values;
    };

    ui::MenuBar& bar = layout_->menu_bar();
    bar.on_click = [this](std::size_t i) {
        const auto index = menu_bar_indices_[i];
        menu_open_ && *menu_open_ == index ? close_overlay() : open_menu(index, false);
    };
    bar.on_caption_hover = [this](std::size_t i) {
        const auto index = menu_bar_indices_[i];
        if (menu_open_ && *menu_open_ != index) open_menu(index, false);  // открытое меню следует за мышью
    };

#if B3ED_WITH_TOOLS
    ui::TreeView& tree = layout_->sidebar();
    tree.on_toggle = [this](std::size_t i) { sidebar_toggle(i); };
    tree.on_activate = [this](std::size_t i) { sidebar_open(i); };
    tree.on_context_menu = [this](std::size_t, float x, float y) {
        pending_context_menu_ = std::pair{x, y};
    };
    tree.on_drag = [this](std::size_t, float x, float y) {
        layout_->sidebar().set_drop_target(tree_drop_row(x, y));
    };
    tree.on_drop = [this](std::size_t row, float x, float y) {
        layout_->sidebar().set_drop_target(std::nullopt);
        const auto target = tree_drop_row(x, y);
        if (target) pending_tree_drop_ = std::pair{row, *target};
    };
#endif
}

// Новая группа (сплит): заголовки вкладок, закрытие по ×, подсказка пустой группы.
void EditorApp::configure_group(ui::EditorGroup& g) {
    g.set_tab_provider([this](const ui::EditorWidget& e) { return tab_info(e); });
    g.on_close_requested = [this](ui::EditorWidget& e) { close_view(e); };
    g.on_new_requested = [this, &g] {
        group_ = &g;
        new_file();
    };
    g.on_clicked = [this, &g] { group_ = &g; };
    g.on_tab_drag = [this](ui::EditorWidget&, float x, float y) {
        split_->set_drop_highlight(split_->drop_target(x, y));
    };
    g.tab_bar().on_drag_cancel = [this] {
        split_->set_drop_highlight(std::nullopt);
        pending_tab_drop_.reset();
    };
    g.on_tab_drop = [this](ui::EditorWidget& view, float x, float y) {
        split_->set_drop_highlight(std::nullopt);
        // Перенос удаляет вид (а может, и группу) под мышью — после обработки события.
        if (auto target = split_->drop_target(x, y))
            pending_tab_drop_ = PendingTabDrop{&view, *target};
    };
    g.set_start_actions(start_actions_);
    g.on_start_action = [this](std::string_view command) { execute(std::string(command)); };
    g.on_compare = [this](ui::EditorWidget& e) {
        host_->set_focus(&e);
        compare_with_disk(buffer_of(&e));
    };
}

// Отмена завершает жест до отпускания мыши и убирает также отложенный перенос.
void EditorApp::cancel_tab_drag() {
    for (ui::EditorGroup* group : split_->groups()) group->tab_bar().cancel_drag();
    split_->set_drop_highlight(std::nullopt);
    pending_tab_drop_.reset();
}

// Вкладку бросили: на полосу — на это место, в середину группы — в неё, к краю — в новый сплит.
void EditorApp::drop_tab(ui::EditorWidget& view, const ui::TabDropTarget& target) {
    ui::EditorGroup* source = group_of(&view);
    const auto groups = split_->groups();
    if (!source || !buffer_of(&view) || std::ranges::find(groups, target.group) == groups.end())
        return;
    if (target.split) {
        if (target.group == source && source->editors().size() < 2)
            return;  // единственную — некуда
        move_view_to(view, split_->split(*target.group, *target.split));
        return;
    }
    if (target.group == source) {
        source->move(view, target.index.value_or(source->editors().size()));
        source->activate(view);
        group_ = source;
        return;
    }
    move_view_to(view, *target.group, target.index);
}

// ---- сплиты
std::optional<ui::SplitDirection> EditorApp::parse_direction(const json::Object& args) {
    const json::Value* v = args.find("direction");
    const std::string* s = v ? v->as_string() : nullptr;
    if (!s) return std::nullopt;
    if (*s == "left") return ui::SplitDirection::kLeft;
    if (*s == "right") return ui::SplitDirection::kRight;
    if (*s == "up") return ui::SplitDirection::kUp;
    if (*s == "down") return ui::SplitDirection::kDown;
    return std::nullopt;
}

// Новый вид показывает то же место, что исходный (курсоры, прокрутка).
void EditorApp::copy_view_state(const ui::EditorWidget& from, ui::EditorWidget& to) {
    to.controller().set_selections(from.controller().selections());
    to.controller().scroll_to(from.controller().scroll_x(), from.controller().scroll_y());
}

// Разделить активную группу: в новой — второй вид того же файла (как в VS Code).
void EditorApp::split_active(ui::SplitDirection direction) {
    const ui::EditorWidget* source = group_->active();
    ui::EditorGroup& created = split_->split(*group_, direction);
    group_ = &created;
    if (Buffer* b = buffer_of(source)) {
        ui::EditorWidget& view = open_view(*b);
        copy_view_state(*source, view);
    }
    host_->set_focus(created.active());
}

void EditorApp::focus_group(ui::EditorGroup* g) {
    if (!g) return;
    group_ = g;
    host_->set_focus(g->active());  // пустая группа — фокуса нет, но новые файлы откроются в ней
}

// Перенести активную вкладку в соседнюю группу (нет соседа — создать сплит).
void EditorApp::move_view(ui::SplitDirection direction) {
    ui::EditorWidget* view = group_->active();
    if (!buffer_of(view)) return;
    ui::EditorGroup* target = split_->neighbor(*group_, direction);
    if (!target) {
        if (group_->editors().size() < 2) return;  // единственную вкладку переносить некуда
        target = &split_->split(*group_, direction);
    }
    move_view_to(*view, *target);
}

// index — место вкладки в целевой группе (nullopt — справа от активной).
void EditorApp::move_view_to(ui::EditorWidget& view, ui::EditorGroup& target,
                             std::optional<std::size_t> index) {
    Buffer* b = buffer_of(&view);
    if (!b || group_of(&view) == &target) return;
    group_ = &target;
    ui::EditorWidget* moved = nullptr;
    for (ui::EditorWidget* v : views_of(*b))
        if (group_of(v) == &target) moved = v;  // в группе уже есть вид этого файла
    if (moved) {
        if (index) target.move(*moved, *index);
        target.activate(*moved);
    } else {
        moved = &open_view(*b, index);
        copy_view_state(view, *moved);
    }
    remove_view(view);  // буфер остаётся открытым; пустая группа закроется
    host_->set_focus(moved);
}

// Все вкладки — в первую группу, сплиты закрываются.
void EditorApp::join_groups() {
    const auto groups = split_->groups();
    ui::EditorGroup* first = groups.front();
    for (std::size_t i = 1; i < groups.size(); ++i)
        for (ui::EditorWidget* v : std::vector<ui::EditorWidget*>(groups[i]->editors())) {
            bool duplicate = false;
            for (const ui::EditorWidget* other : views_of(*buffer_of(v)))
                duplicate |= group_of(other) == first;
            if (duplicate) {
                remove_view(*v);
            } else {
                move_view_to(*v, *first);
            }
        }
    focus_group(first);
}

// Группа, в которой лежит вид (редактор — прямой ребёнок группы).
ui::EditorGroup* EditorApp::group_of(const ui::EditorWidget* view) {
    return view ? dynamic_cast<ui::EditorGroup*>(view->parent()) : nullptr;
}

// Все виды (вкладки) во всех группах.
std::vector<ui::EditorWidget*> EditorApp::all_views() const {
    std::vector<ui::EditorWidget*> out;
    for (const ui::EditorGroup* g : split_->groups())
        out.insert(out.end(), g->editors().begin(), g->editors().end());
    return out;
}

void EditorApp::register_contexts() {
    state_context_.add("tab_dragging", [this] {
        return json::Value(std::ranges::any_of(
            split_->groups(), [](ui::EditorGroup* group) { return group->tab_bar().dragging(); }));
    });
    state_context_.add("welcome_has_focus", [this] {
        return json::Value(group_->empty() && !overlay_open() &&
                           (!host_->focus() || host_->focus() == group_));
    });
    state_context_.add("editor_has_focus", [this] {
        const auto* view = dynamic_cast<const ui::EditorWidget*>(host_->focus());
        return json::Value(view && buffer_of(view));
    });
    state_context_.add("plugin_panel_visible", [this] {
        return json::Value(layout_->output_panel().visible() ||
                           layout_->document_panel().visible());
    });
    state_context_.add("plugin_panel_has_focus", [this] {
        return json::Value((layout_->output_panel().visible() && host_->focus() &&
                            host_->focus()->is_within(layout_->output_panel())) ||
                           (layout_->document_panel().visible() && document_panel_focused()));
    });
    state_context_.add("plugin_form_has_focus", [this] { return json::Value(layout_->output_panel().visible() && layout_->output_panel().form() && host_->focus() && host_->focus()->is_within(*layout_->output_panel().form())); });
    state_context_.add("plugin_document_view_has_focus", [this] {
        return json::Value(layout_->document_panel().visible() && document_panel_focused());
    });
    state_context_.add("navigation_pending", [this] {
        return json::Value(navigation_request_.has_value() || !opening_.empty() ||
                           !reloading_.empty() || disk_comparison_.has_value());
    });
    state_context_.add("overlay_visible", [this] { return json::Value(!overlay_name().empty()); });
    state_context_.add("overlay_name", [this] { return json::Value(overlay_name()); });
    state_context_.add("completion_active", [this] { return json::Value(completion_.has_value()); });
    state_context_.add("completion_visible", [this] { return json::Value(completion_visible()); });
#if B3ED_WITH_TOOLS
    state_context_.add("terminal_has_focus", [this] { return json::Value(host_->focus() == &layout_->terminal() ||
            ((menu_open_ || context_menu_) && focus_before_menu_ == &layout_->terminal())); });
    state_context_.add("terminal_visible", [this] { return json::Value(layout_->terminal().visible()); });
    state_context_.add("formatting_pending", [this] { return json::Value(static_cast<bool>(formatting_)); });
    state_context_.add("signature_help_visible", [this] { return json::Value(signature_visible()); });
    state_context_.add("sidebar_visible", [this] { return json::Value(layout_->sidebar_visible()); });
    state_context_.add("sidebar_has_focus", [this] { return json::Value(host_->focus() == &layout_->sidebar()); });
    state_context_.add("folder_open", [this] { return json::Value(project_ != nullptr); });
#endif
    state_context_.add("find_panel_visible",
                       [this] { return json::Value(layout_->find_panel().visible()); });
    state_context_.add("find_panel_has_focus",
                       [this] { return json::Value(find_field().has_value()); });
    state_context_.add("find_panel_field", [this] {
        static constexpr std::array<std::string_view, 3> kNames{"find", "replace", "where"};
        const auto f = find_field();
        return json::Value(f ? std::string(kNames[static_cast<std::size_t>(*f)]) : std::string());
    });
    state_context_.add("find_panel_mode", [this] {
        switch (layout_->find_panel().mode()) {
            case ui::FindMode::kFind:
                return json::Value("find");
            case ui::FindMode::kReplace:
                return json::Value("replace");
            case ui::FindMode::kReplaceInFiles:
            case ui::FindMode::kFindInFiles:
                break;
        }
        return json::Value("in_files");
    });
    state_context_.add("find_in_selection", [this] { return json::Value(layout_->find_panel().in_selection()); });
    state_context_.add("find_regex",
                       [this] { return json::Value(layout_->find_panel().query().regex); });
    state_context_.add("find_case_sensitive", [this] {
        return json::Value(layout_->find_panel().query().case_sensitive);
    });
    state_context_.add("find_whole_word",
                       [this] { return json::Value(layout_->find_panel().query().whole_word); });
#if B3ED_WITH_TOOLS
    state_context_.add("replace_preview_active", [this] {
        return json::Value(replace_preview_.has_value() && !replace_preview_->applying &&
                           search_done_reported_ && !replace_preview_->finished);
    });
    state_context_.add("view_is_find_results", [this] {
        const auto* w = dynamic_cast<const ui::EditorWidget*>(host_->focus());
        const Buffer* b = buffer_of(w);
        return json::Value(b && b->id() == results_buffer_id_);
    });
#endif
    const std::vector<std::string> registered = state_context_.keys();
    for (const std::string_view key : ui::kAppStateKeys)
        B3ED_VERIFY_MSG(std::ranges::find(registered, key) != registered.end(),
                        "state context key without a value");
    B3ED_VERIFY_MSG(registered.size() == ui::kAppStateKeys.size(),
                    "state key missing in kAppStateKeys");
    // Порядок цепочки не важен: ключи у провайдеров не пересекаются.
    contexts_.add(state_context_);
    contexts_.add(editor_context_);
    contexts_.add(language_context_);
    contexts_.add(settings_context_);
}

std::string EditorApp::overlay_name() const {
    if (settings_dialog_->visible()) return "settings";
    if (menu_open_) return "menu";
    if (context_menu_) return "context_menu";
    if (quick_->is_open()) return quick_->name();
    return {};
}

void EditorApp::layout() {
    const render::Rect window{0, 0, static_cast<float>(window_->pixel_width()),
                              static_cast<float>(window_->pixel_height())};
    host_->set_bounds(window);
    if (quick_->is_open()) quick_->place(window);
    if (settings_dialog_->visible()) settings_dialog_->place(window);
    if (menu_open_) place_menu_popup();
}

Buffer* EditorApp::buffer_of(const ui::EditorWidget* view) const {
    const auto it = buffer_of_.find(view);
    return it == buffer_of_.end() ? nullptr : it->second;
}

// Редактор, к которому применяются команды editor.*: в фокусе (вкладка или поле ввода
// быстрой панели), иначе активная вкладка; nullptr — вкладок нет.
ui::EditorController* EditorApp::active_editor() {
#if B3ED_WITH_TOOLS
    if (host_->focus() == &layout_->terminal()) return nullptr;
#endif
    if (auto* w = dynamic_cast<ui::EditorWidget*>(host_->focus())) return &w->controller();
    if (settings_dialog_->visible()) return nullptr;
    if (layout_->output_panel().form() && host_->focus() && host_->focus()->is_within(*layout_->output_panel().form())) return nullptr;
    if (document_panel_focused()) return nullptr;
    ui::EditorWidget* active = group_->active();
    return active ? &active->controller() : nullptr;
}

Buffer* EditorApp::active_buffer() const {
    return buffer_of(group_->active());
}

std::vector<ui::EditorWidget*> EditorApp::views_of(const Buffer& b) const {
    std::vector<ui::EditorWidget*> out;
    std::ranges::copy_if(all_views(), std::back_inserter(out),
                         [&](const ui::EditorWidget* e) { return buffer_of(e) == &b; });
    return out;
}

// Новый вид буфера — вкладкой в активной группе (index — место; по умолчанию справа от активной).
ui::EditorWidget& EditorApp::open_view(Buffer& b, std::optional<std::size_t> index,
                                       bool activate_now) {
    const bool first_view = !saved_connections_.contains(b.id());
    if (!saved_connections_.contains(b.id()))
        saved_connections_[b.id()] =
            b.on_saved().connect([this](const std::filesystem::path& path) { on_saved(path); });
    auto editor = std::make_unique<ui::EditorWidget>(
        b.document_ptr(), measurer_, clipboard_, glyphs_,
        ui::EditorOptions{});
    editor->apply_settings(*settings_, language_id(b));
    editor->set_caret_blink(settings_->get_bool("caret_blink"));
    editor->controller().set_snippet_variables([this, id = b.id()] {
        SnippetVariables variables;
        const auto* buffer = workspace_.find(id);
        if (!buffer) return variables;
        const auto path = buffer->path().value_or(std::filesystem::path{});
        variables["TM_FILENAME"] = buffer->name();
        variables["TM_FILENAME_BASE"] = fs::to_utf8(fs::from_utf8(buffer->name()).stem());
        variables["TM_DIRECTORY"] = fs::to_utf8(path.parent_path());
        variables["TM_FILEPATH"] = fs::to_utf8(path);
#if B3ED_WITH_TOOLS
        if (project_) {
            const auto root = project_->root_path();
            variables["WORKSPACE_FOLDER"] = fs::to_utf8(root);
            variables["WORKSPACE_NAME"] = fs::to_utf8(root.filename());
            variables["RELATIVE_FILEPATH"] = fs::to_utf8(path.lexically_relative(root));
        }
#endif
        return variables;
    });
    editor->view().set_theme(theme_);
    ui::EditorWidget* view = editor.get();
#if B3ED_WITH_TOOLS
    if (b.id() == results_buffer_id_) {
        view->on_double_click = [this] { pending_goto_result_ = true; };
        view->controller().set_highlights(results_highlights_);
    }
#endif
    navigation_views_[view] = next_navigation_view_++;
    if (!navigation_connections_.contains(b.id()))
        navigation_connections_[b.id()] = b.document().on_change().connect(
            [this, &b](const DocumentChange& change) {
                navigation_history_.rebase(b.id(), change.changes, change.after);
                // Фоновая правка тоже обновляет черновик сессии, даже без нового ввода.
                if (!b.scratch()) touch_session();
            });
    if (!plugin_changed_connections_.contains(b.id()))
        plugin_changed_connections_[b.id()] = b.document().on_change().connect(
            [this, id = b.id()](const DocumentChange& change) { plugin_document_changed(id, change); });
    buffer_of_[view] = &b;  // до add: группа сразу спросит заголовок вкладки
    group_->add(std::move(editor), index, activate_now);
#if B3ED_WITH_TOOLS
    attach_syntax(b);
    git_track(b);
    git_apply_changes(b);  // новый вид того же файла — сразу с отметками
    lsp_attach(b);
    lsp_apply_diagnostics(b);
#endif
    view->controller().set_decorations(plugin_decorations_.snapshot(b.id()));
    if (first_view) plugin_event("document_opened", &b);
    return *view;
}

// Сохранён файл: settings.json и т. п. применяются сразу, дерево видит новые файлы.
void EditorApp::on_saved(const std::filesystem::path& path) {
#if B3ED_WITH_TOOLS
    if (path.filename() == ".gitignore") index_dirty_ = true;
#endif
    for (const auto& buffer : workspace_.buffers())
        if (buffer->path() && *buffer->path() == path) plugin_event("document_saved", buffer.get());
#if B3ED_WITH_TOOLS
    for (const auto& b : workspace_.buffers())
        if (b->path() && *b->path() == path)
            attach_syntax(*b);  // «Сохранить как» дало имя — язык мог появиться
    if (language_catalog_ && std::ranges::any_of(language_catalog_->packages, [&](const auto& package) {
        return std::ranges::any_of(package->files, [&](const auto& file) { return file.lexically_normal() == path.lexically_normal(); });
    })) reload_plugins();
#endif
    const auto icons_path = icon_theme_path(settings_->get_string("icon_theme"),
        options_.settings_file ? options_.settings_file->parent_path() : std::filesystem::path{}, plugin_catalog_.get());
    const auto theme_path = color_theme_path(settings_->get_string("color_theme"),
        options_.settings_file ? options_.settings_file->parent_path() : std::filesystem::path{}, plugin_catalog_.get());
    if ((icons_path && path.lexically_normal() == icons_path->lexically_normal()) ||
        (theme_path && path.lexically_normal() == theme_path->lexically_normal())) {
        const bool plugin_resource = plugin_catalog_ && std::ranges::any_of(plugin_catalog_->resources,
            [&](const auto& resource) { return resource.path.lexically_normal() == path.lexically_normal(); });
        if (plugin_resource) reload_plugins();
        else reload_themes();
    }
    std::error_code ec;
    if (options_.settings_file && std::filesystem::equivalent(path, *options_.settings_file, ec))
        reload_config(true);
    if (const auto file = keybindings_file(); file && std::filesystem::equivalent(path, *file, ec))
        reload_config(true);
    if (const auto file = menu_file(); file && std::filesystem::equivalent(path, *file, ec))
        load_menu();
#if B3ED_WITH_TOOLS
    if (const auto file = project_settings_file();
        file && std::filesystem::equivalent(path, *file, ec))
        reload_config(true);
    if (project_ && !project_->reveal(path)) project_->refresh();
    git_request_status();
#endif
    for (const auto& b : workspace_.buffers())
        if (b->path() && *b->path() == path) {
            navigation_history_.set_path(b->id(), b->path());
#if B3ED_WITH_TOOLS
            lsp_saved(*b);
#endif
        }
}

// Уже открыт: вид в активной группе — переключиться на него; иначе — перейти в группу,
// где он открыт. false — видов нет.
bool EditorApp::activate_existing_view(const Buffer& b) {
    const auto views = views_of(b);
    if (views.empty()) return false;
    ui::EditorWidget* target = views.front();
    for (ui::EditorWidget* v : views)
        if (group_of(v) == group_) target = v;
    activate_view(*target);
    return true;
}

void EditorApp::activate_view(ui::EditorWidget& view) {
    if (ui::EditorGroup* g = group_of(&view)) {
        group_ = g;
        g->activate(view);
    }
}

void EditorApp::new_file() {
    open_view(workspace_.new_untitled());
}

// Закрыть вкладку; force — без вопросов о несохранённом.
void EditorApp::close_view(ui::EditorWidget& view, bool force) {
    Buffer* b = buffer_of(&view);
    if (!b) return;
    const bool last_view = views_of(*b).size() == 1;
    if (last_view) {
        const auto token = navigation_views_.at(&view);
        auto resume = [this, pointer = &view, token](bool confirmed) {
            const auto found = navigation_views_.find(pointer);
            if (found != navigation_views_.end() && found->second == token)
                close_view(*pointer, confirmed);
        };
        const bool discard = force || may_discard({b}, resume);
        if (defer_saves({b}, std::format("close:{}", token), [resume] { resume(false); }))
            return;
        if (!discard) return;
    }
    if (last_view && session_restorer_ && b->path())
        session_closed_while_loading_.push_back(*b->path());
    if (last_view) {
        cancel_reload(b->id());
        plugin_event("document_closed", b);
    }
    remove_view(view);
    if (last_view) {
        navigation_history_.set_path(b->id(), b->path());
        navigation_connections_.erase(b->id());
        saved_connections_.erase(b->id());
        save_errors_.erase(b->id());
        plugin_changed_connections_.erase(b->id());
#if B3ED_WITH_TOOLS
        highlighters_.erase(b->id());
#endif
        syntax_override_.erase(b->id());
        languages_.erase(b->id());
#if B3ED_WITH_TOOLS
        git_forget(b->id());
        lsp_detach(b->id());
#endif
        plugin_decorations_.remove_buffer(b->id());
        workspace_.close(*b);
    }
    if (!host_->focus() && !overlay_open()) host_->set_focus(group_->active());
}

void EditorApp::remove_view(ui::EditorWidget& view) {
    if (last_focused_view_ == &view) last_focused_view_ = nullptr;
    if (focus_before_blur_ == &view) focus_before_blur_ = nullptr;
    if (focus_before_menu_ == &view) focus_before_menu_ = nullptr;
    if (focus_after_quick_ == &view) focus_after_quick_ = nullptr;
    if (focus_before_settings_ == &view) focus_before_settings_ = nullptr;
    if (last_primary_owner_ == &view.controller()) last_primary_owner_ = nullptr;
    find_.forget(view.controller());
    if (pending_tab_drop_ && pending_tab_drop_->view == &view) pending_tab_drop_.reset();
    ui::EditorGroup* g = group_of(&view);
    if (!g) return;
    (void)g->remove(view);  // активной становится последняя использованная
    buffer_of_.erase(&view);
    navigation_views_.erase(&view);
    // Опустевший сплит закрывается (последняя группа остаётся всегда).
    if (g->empty() && split_->groups().size() > 1) {
        ui::EditorGroup* next = split_->neighbor(*g, ui::SplitDirection::kLeft);
        if (!next) next = split_->neighbor(*g, ui::SplitDirection::kUp);
        split_->remove(*g);
        if (!next) next = split_->groups().front();
        if (group_ == g) group_ = next;
        if (!host_->focus() && !overlay_open()) host_->set_focus(next->active());
    }
}

void EditorApp::close_all() {
    close_views(all_views());
}

void EditorApp::close_views(const std::vector<ui::EditorWidget*>& views, bool force) {
    std::vector<Buffer*> all;
    std::vector<std::pair<ui::EditorWidget*, std::uint64_t>> tokens;
    for (auto* view : views) {
        if (auto* buffer = buffer_of(view)) {
            if (std::ranges::find(all, buffer) == all.end()) all.push_back(buffer);
            tokens.emplace_back(view, navigation_views_.at(view));
        }
    }
    const auto resume = [this, tokens](bool confirmed) {
        std::vector<ui::EditorWidget*> remaining;
        for (const auto& [pointer, token] : tokens) {
            const auto found = navigation_views_.find(pointer);
            if (found != navigation_views_.end() && found->second == token)
                remaining.push_back(pointer);
        }
        close_views(remaining, confirmed);
    };
    const bool discard = force || may_discard(all, resume);
    if (defer_saves(all, "close_all", [resume] { resume(false); })) return;
    if (!discard) return;
    for (auto* view : views) close_view(*view, true);
}

// Перед вопросом даём текущему автосохранению закончиться.
bool EditorApp::may_discard(const std::vector<Buffer*>& buffers, std::function<void(bool)> proceed,
                            bool whole_workspace) {
    std::vector<Buffer*> unsaved;
    for (Buffer* b : buffers) {
        (void)b->check_disk_deletion();
        if (b->is_modified() && b->auto_save().enabled() && b->path() && !b->auto_save().paused())
            auto_save_buffer(*b);
        if (b->is_modified()) unsaved.push_back(b);
    }
    if (std::ranges::any_of(buffers, [this](const Buffer* b) { return saving_.contains(b->id()); })) {
        set_status("Saving before closing…", false);
        return false;
    }
    if (unsaved.empty()) return true;
    if (overlay_name() == "confirm_unsaved") return false;

    std::vector<std::uint64_t> ids;
    for (const auto* b : unsaved) ids.push_back(b->id());

    // Фоновые правки плагинов могут прийти, пока открыт диалог.
    using Version = std::tuple<std::uint64_t, std::uint64_t, LineEnding, Encoding, bool>;
    std::vector<Version> versions;
    for (const auto* b : buffers) {
        const auto& doc = b->document();
        versions.emplace_back(b->id(), doc.version(), doc.line_ending(), doc.encoding(), doc.has_bom());
    }

    ui::QuickPanelSpec spec;
    spec.name = "confirm_unsaved";
    const bool single = unsaved.size() == 1;
    spec.placeholder = single ? std::format("Save changes in {}?", unsaved.front()->name())
                              : std::format("Save changes in {} files?", unsaved.size());
    const bool needs_path = single &&
                            (!unsaved.front()->path() || unsaved.front()->auto_save().conflict());
    spec.items = [single, needs_path](std::string_view) {
        const std::string_view save_label = needs_path ? "Save As…" : "Save";
        return std::vector<ui::QuickItem>{
            {.id = "cancel", .label = "Cancel"},
            {.id = "save", .label = single ? std::string(save_label) : "Save All"},
            {.id = "discard", .label = "Discard Changes"},
        };
    };
    spec.on_accept = [this, ids = std::move(ids), versions = std::move(versions),
                      proceed = std::move(proceed), whole_workspace](const ui::QuickItem* item, std::string_view) {
        if (item && item->id == "save") {
            defer([this, ids, proceed] { save_before_discard(ids, [proceed] { proceed(false); }); });
        } else if (item && item->id == "discard") {
            defer([this, versions, proceed, whole_workspace] {
                const bool current = std::ranges::all_of(versions, [this](const Version& version) {
                    const auto& [id, revision, ending, encoding, bom] = version;
                    const auto* buffer = workspace_.find(id);
                    if (!buffer) return true;
                    const auto& doc = buffer->document();
                    return doc.version() == revision && doc.line_ending() == ending &&
                           doc.encoding() == encoding && doc.has_bom() == bom;
                });
                const bool new_changes = whole_workspace && std::ranges::any_of(
                    workspace_.buffers(), [&](const auto& buffer) {
                        return buffer->is_modified() && std::ranges::none_of(versions, [&](const auto& version) {
                            return std::get<0>(version) == buffer->id();
                        });
                    });
                proceed(current && !new_changes);
            });
        }
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
    quick_->input().set_visible(false);
    host_->set_focus(nullptr);
    return false;
}

// Ждём публикации каждого файла. Отмена Save As и ошибки оставляют вкладки открытыми.
void EditorApp::save_before_discard(std::vector<std::uint64_t> ids, std::function<void()> proceed) {
    while (!ids.empty()) {
        const auto id = ids.front();
        ids.erase(ids.begin());
        auto* buffer = workspace_.find(id);
        if (!buffer || !buffer->is_modified()) continue;
        auto after_save = [this, id, ids = std::move(ids), proceed = std::move(proceed)] {
            if (save_errors_.contains(id)) return;
            save_before_discard(ids, proceed);
        };
        auto wait_for_save = [this, id, after_save] {
            auto* target = workspace_.find(id);
            if (!target || !defer_saves({target}, std::format("confirm_save:{}", id), after_save))
                after_save();
        };
        if (!buffer->path() || buffer->auto_save().conflict()) {
            show_file_dialog(ui::PathPickerMode::kSaveFile, buffer, std::move(wait_for_save));
        } else if (request_save(*buffer, *buffer->path(), false, false)) {
            wait_for_save();
        }
        return;
    }
    proceed();
}

// Набор IME в одном из видов буфера — не сохраняем посреди композиции.
bool EditorApp::composing(const Buffer& b) const {
    return std::ranges::any_of(
        views_of(b), [](const ui::EditorWidget* e) { return !e->controller().preedit().empty(); });
}

ui::TabInfo EditorApp::tab_info(const ui::EditorWidget& view) const {
    const Buffer* b = buffer_of(&view);
    if (!b) return {.title = "?", .detail = {}, .modified = false};
    ui::TabInfo info{.title = b->name(), .detail = {}, .modified = b->is_modified()};
    // Одноимённые файлы различаем по каталогу.
    if (b->path()) {
        info.path = fs::to_utf8(*b->path());
        std::vector<std::filesystem::path> others;
        for (const auto& other : workspace_.buffers())
            if (other.get() != b && other->path() && other->name() == info.title)
                others.push_back(other->path()->parent_path());
        const bool ambiguous = !others.empty();
        auto parent = b->path()->parent_path();
        auto suffix = parent.filename();
        while (!others.empty()) {
            std::erase_if(others, [&](const auto& path) { return path.filename() != parent.filename(); });
            if (others.empty() || parent == parent.root_path()) break;
            parent = parent.parent_path();
            for (auto& path : others) path = path.parent_path();
            suffix = parent.filename() / suffix;
        }
        if (ambiguous)
            info.detail = fs::to_utf8(parent == parent.root_path() ? parent / suffix : suffix);
    }
    return info;
}

}  // namespace b3ed::app
