// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/editor_app.hpp"

namespace b3ed::app {
void EditorApp::open_settings(std::string_view category) {
    close_overlay();
    close_popups();
    focus_before_settings_ = host_->focus();
    settings_dialog_->place(host_->root().bounds());
    host_->show_overlay(*settings_dialog_, [this](const platform::MouseButtonEvent&) {
        if (!settings_dialog_->cancel_choices()) close_overlay();
        return true;
    });
    const auto* buffer = active_buffer();
    settings_dialog_->open(category, buffer ? language_id(*buffer) : std::string{});
    font_catalog_requested_ = true;
    reload_themes();
}

#if B3ED_WITH_TOOLS
syntax::SyntaxService& EditorApp::syntax_service() {
    if (!syntax_) syntax_ = std::make_unique<syntax::SyntaxService>([p = platform_] { p->wake(); });
    return *syntax_;
}
const syntax::Languages& EditorApp::syntax_languages() const {
    return language_catalog_ ? *language_catalog_->languages : syntax::Languages::builtin();
}
std::shared_ptr<const syntax::Language> EditorApp::compiled_language(std::string_view id) const {
    return language_catalog_ ? language_catalog_->get(id) : syntax::Languages::builtin().get(id);
}
void EditorApp::poll_language_catalog() {
    auto ready = language_loader_->take();
    if (!ready || ready->owner != plugin_catalog_) return;
    if (!ready->catalog) { plugin_log(ready->catalog.error().message, true); return; }
    const auto previous_servers = lsp_specs_;
    language_catalog_ = std::move(*ready->catalog);
    for (const auto& diagnostic : language_catalog_->diagnostics) plugin_log(diagnostic, true);
    std::vector<std::string> ids{"plain"};
    for (const auto& spec : syntax_languages().specs()) ids.push_back(spec.id);
    const auto owner = plugin_catalog_;
    settings_->set_known_languages(std::move(ids));  // перепроверка сохранённых слоёв без файлового I/O
    if (owner != plugin_catalog_) return;
    for (const auto& diagnostic : settings_->diagnostics()) report_problem(diagnostic);
    lsp_reload_specs();
    lsp_reconcile_specs(previous_servers);
    const bool waited = std::exchange(syntax_wait_, false);
    for (const auto& buffer : workspace_.buffers()) attach_syntax(*buffer);
    for (const auto& buffer : workspace_.buffers()) if (!views_of(*buffer).empty()) lsp_attach(*buffer);
    syntax_wait_ = waited;
    if (std::exchange(plugin_startup_pending_, false)) {
        const auto depth = std::exchange(plugin_depth_, plugin_reload_depth_);
        plugin_event("startup", active_buffer());
        for (const auto& buffer : workspace_.buffers()) plugin_event("document_opened", buffer.get());
        plugin_depth_ = depth;
    }
    if (quick_->is_open() && quick_->name() == "set_syntax") quick_->refresh();
    force_redraw_ = true;
}

// Язык буфера для подсветки: выбранный вручную, иначе (если подсветка включена) — по
// имени файла, первой строке и настройкам.
std::optional<std::string_view> EditorApp::language_for(const Buffer& b) const {
    if (!syntax_override_.contains(b.id()) && !settings_->get_bool("syntax_highlighting"))
        return std::nullopt;
    return detect_language(b);
}

// Id языка буфера для языковых настроек и контекста ("plain" — без языка); не зависит
// от того, включена ли подсветка.
std::string EditorApp::language_id(const Buffer& b) const {
    return std::string(detect_language(b).value_or("plain"));
}

// Язык (spec) буфера: выбранный вручную или определённый по файлу.
const syntax::LanguageSpec* EditorApp::language_spec(const Buffer& b) const {
    const auto id = detect_language(b);
    if (!id) return nullptr;
    const auto& specs = syntax_languages().specs();
    const auto spec = std::ranges::find(specs, *id, &syntax::LanguageSpec::id);
    return spec != specs.end() ? &*spec : nullptr;
}

std::optional<std::string_view> EditorApp::detect_language(const Buffer& b) const {
    if (const auto it = syntax_override_.find(b.id()); it != syntax_override_.end()) {
        if (it->second == "plain") return std::nullopt;
        const auto& specs = syntax_languages().specs();
        const auto spec = std::ranges::find(specs, it->second, &syntax::LanguageSpec::id);
        return spec != specs.end() ? std::optional<std::string_view>(spec->id) : std::nullopt;
    }
    if (b.scratch()) return std::nullopt;
    std::vector<std::pair<std::string, std::string>> associations;
    if (const json::Object* o = settings_->get("file_associations").as_object())
        for (const auto& [pattern, value] : *o)
            if (const std::string* id = value.as_string()) associations.emplace_back(pattern, *id);
    const TextSnapshot& text = b.document().text();
    const std::string first_line = text.substr(0, std::min<std::size_t>(text.line_end(0), 256));
    const std::filesystem::path name = b.path() ? *b.path() : fs::from_utf8(b.name());
    return syntax_languages().detect(name, first_line, associations);
}

// Создать/заменить/убрать подсветку буфера и раздать её всем его видам.
void EditorApp::attach_syntax(Buffer& b) {
    std::optional<std::string_view> id = language_for(b);
    if (b.document().text().size() > kMaxHighlightSize) id.reset();
    const auto it = highlighters_.find(b.id());
    const auto compiled = id ? compiled_language(*id) : nullptr;
    const bool same = it != highlighters_.end() && compiled && &it->second->language() == compiled.get();
    if (!same) {
        if (it != highlighters_.end()) {
            for (ui::EditorWidget* v : views_of(b)) v->view().set_styler(nullptr);
            highlighters_.erase(it);
        }
        if (id) {
            if (const auto& lang = compiled;
                lang && lang->query()) {
                auto h = std::make_unique<syntax::Highlighter>(syntax_service(), lang, b.document_ptr());
                // Обычный файл — сразу в цвете, огромный не ждём; при восстановлении сессии
                // ждём только видимые вкладки (restore_session).
                if (syntax_wait_) (void)h->wait_ready(std::chrono::milliseconds(30));
                highlighters_[b.id()] = std::move(h);
            }
        }
    }
    const auto h = highlighters_.find(b.id());
    for (ui::EditorWidget* v : views_of(b))
        v->view().set_styler(h != highlighters_.end() ? h->second.get() : nullptr);
    // Сменился язык (Set Syntax, «Сохранить как» с расширением) — языковые настройки видов.
    std::string language = language_id(b);
    const auto [known, inserted] = languages_.try_emplace(b.id(), language);
    const bool language_changed = !inserted && known->second != language;
    if (language_changed) {
        known->second = std::move(language);
        for (ui::EditorWidget* v : views_of(b))
            v->apply_settings(*settings_, known->second);
    }
    const auto* spec = language_spec(b);
    const auto prefix = spec ? std::string_view(spec->line_comment) : std::string_view{};
    const auto indentation = spec ? spec->indentation : IndentSyntax::None;
    const auto block_comment = spec ? spec->block_comment : BlockComment{};
    for (ui::EditorWidget* view : views_of(b)) {
        if (view->controller().options().line_comment == prefix && view->controller().options().indent_syntax == indentation &&
            view->controller().options().block_comment == block_comment) continue;
        auto options = view->controller().options(); options.line_comment = prefix; options.indent_syntax = indentation;
        options.block_comment = block_comment;
        view->controller().set_options(options);
    }
    // Сначала параметры и метаданные всех видов, затем уведомления потребителям языка.
    if (language_changed) {
        lsp_detach(b.id());  // другой язык — другой сервер
        lsp_attach(b);
        if (plugins_ && plugin_catalog_ && !plugin_startup_pending_) {
            plugins_->invalidate_document(b.id(), static_cast<std::int64_t>(b.document().version()));
            if (const auto status = plugins_->activate_language(plugin_context(&b), plugin_depth_); !status)
                plugin_log(status.error().message, true);
        }
    }
}

void EditorApp::open_set_syntax() {
    const Buffer* b = active_buffer();
    if (!b) return;
    ui::QuickPanelSpec spec;
    spec.name = "set_syntax";
    spec.placeholder = "Syntax for this file";
    spec.items = [this, id = b->id()](std::string_view query) {
        std::vector<ui::QuickItem> items;
        const auto current = highlighters_.find(id);
        const std::string_view active =
            current != highlighters_.end() ? std::string_view(current->second->language().spec().id) : "plain";
        items.push_back(
            {.id = "plain", .label = "Plain Text", .hint = active == "plain" ? "current" : ""});
        for (const syntax::LanguageSpec& s : syntax_languages().specs())
            items.push_back({.id = std::string(s.id),
                             .label = std::string(s.name),
                             .hint = active == s.id ? "current" : ""});
        ui::fuzzy_filter(items, query);
        return items;
    };
    spec.on_accept = [this, id = b->id()](const ui::QuickItem* item, std::string_view) {
        if (item) {
            syntax_override_[id] = item->id;
            if (Buffer* target = workspace_.find(id)) attach_syntax(*target);
        }
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
}

#endif
void EditorApp::open_set_line_ending() {
    const auto* buffer = active_buffer();
    if (!buffer || buffer->document().read_only()) return;
    constexpr std::array formats{LineEnding::LF, LineEnding::CRLF, LineEnding::CR};
    ui::QuickPanelSpec spec;
    spec.name = "set_line_ending";
    spec.placeholder = "Line ending for this file";
    spec.items = [formats, active = buffer->document().line_ending()](std::string_view query) {
        std::vector<ui::QuickItem> items;
        for (const auto format : formats) {
            const std::string name(to_string(format));
            items.push_back({.id = name, .label = name, .hint = format == active ? "current" : ""});
        }
        ui::fuzzy_filter(items, query);
        return items;
    };
    spec.on_accept = [this, formats, id = buffer->id()](const ui::QuickItem* item, std::string_view) {
        auto* target = workspace_.find(id);
        if (item && target && !target->document().read_only()) {
            for (const auto format : formats) {
                if (to_string(format) != item->id || target->document().line_ending() == format) continue;
                target->document().set_line_ending(format);
                target->auto_save().on_edit(Clock::now());
                touch_session();
                break;
            }
        }
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
}

float EditorApp::font_px() const {
    const auto base = static_cast<float>(settings_->get_number("font_size"));
    return std::max(4.0F, base + zoom_) * window_->display_scale();
}

// Применить изменившиеся настройки на лету.
void EditorApp::apply_settings(const std::vector<std::string>& keys) {
    const auto changed = [&](std::string_view k) {
        return std::ranges::find(keys, k) != keys.end();
    };
    if (changed("color_theme") || changed("icon_theme") || changed("icon_theme_overrides")) reload_themes();
    if (changed("plugins") || changed("disabled_plugins") || changed("plugin_settings")) reload_plugins();
    if (changed("font_face") || changed("font_size")) {
        reload_font();
        layout();
    } else if (changed("ui_font_face")) {
        reload_interface_font();
        layout();
        if (quick_->is_open()) quick_->refresh();
        if (settings_dialog_->visible()) settings_dialog_->refresh();
    }
#if B3ED_WITH_TOOLS
    if (changed("terminal_height")) layout_->set_terminal_height(static_cast<float>(settings_->get_number("terminal_height")) * window_->display_scale());
    if (changed("caret_blink")) layout_->terminal().set_caret_blink(settings_->get_bool("caret_blink"));
#endif
    if (changed("text_contrast"))
        renderer_->set_text_contrast(static_cast<float>(settings_->get_number("text_contrast")));
    if (changed("auto_save") || changed("auto_save_delay")) configure_auto_save();
#if B3ED_WITH_TOOLS
    if (changed("git") || changed("git_diff_base")) git_refresh();
    if (changed("lsp") || changed("lsp_servers")) lsp_restart();
    if (changed("syntax_highlighting") || changed("file_associations"))
        for (const auto& b : workspace_.buffers()) attach_syntax(*b);
#endif
    if (changed("menu_bar")) layout_->set_menu_bar_visible(settings_->get_bool("menu_bar"));
    if (std::ranges::any_of(keys, [](const auto& key) { return key.starts_with("menu_"); })) refresh_menu_bar();
#if B3ED_WITH_TOOLS
    if (changed("sidebar_width"))
        layout_->set_sidebar_width(static_cast<float>(settings_->get_int("sidebar_width")) *
                                   window_->display_scale());
    if (project_ && (changed("folder_exclude_patterns") || changed("file_exclude_patterns"))) {
        project_->set_filter(file_filter_from_settings(*settings_));
        index_dirty_ = true;
    }
    if (changed("respect_gitignore")) index_dirty_ = true;
#endif
    const bool editor_changed = ui::EditorSettings::affected(keys);
    if (changed("caret_blink") || editor_changed) {
        for (ui::EditorWidget* e : all_views()) {
            if (changed("caret_blink")) e->set_caret_blink(settings_->get_bool("caret_blink"));
            if (editor_changed) {
                const Buffer* b = buffer_of(e);
                e->apply_settings(*settings_, b ? language_id(*b) : "plain");
            }
        }
    }
    force_redraw_ = true;
    settings_dialog_->refresh();
}

std::optional<std::filesystem::path> EditorApp::config_file(std::string_view name) const {
    if (!options_.settings_file) return std::nullopt;
    return options_.settings_file->parent_path() / name;
}

std::optional<std::filesystem::path> EditorApp::keybindings_file() const {
    return config_file("keybindings.json");
}

std::optional<std::filesystem::path> EditorApp::menu_file() const {
    return config_file("menu.json");
}

// Открыть пользовательский конфиг во вкладке (нет файла — создать с подсказкой).
void EditorApp::open_config_file(const std::optional<std::filesystem::path>& file,
                                 std::string_view template_text) {
    if (!file) {
        set_status("Cannot locate the user configuration directory", true);
        return;
    }
    std::error_code ec;
    if (!std::filesystem::exists(*file, ec)) {
        std::filesystem::create_directories(file->parent_path(), ec);
        if (auto st = fs::write_file_atomic(*file, template_text); !st) {
            set_status(st.error().message, true);
            return;
        }
    }
    open_file(*file);
}

// Справочный текст (настройки и клавиши по умолчанию) — безымянной вкладкой.
void EditorApp::open_text_view(std::string name, std::string_view text) {
    for (const auto& b : workspace_.buffers()) {
        if (!b->path() && b->name() == name) {  // уже открыт — переключиться
            activate_existing_view(*b);
            return;
        }
    }
    Buffer& b = workspace_.new_untitled(text);
    b.set_display_name(std::move(name));
    open_view(b);
}

// Встроенный кеймап + пользовательский keybindings.json поверх.
void EditorApp::load_keymap() {
    std::vector<std::string> diags;
    ui::Keymap k = ui::default_keymap(&registry_, &diags, &contexts_);
    for (const auto& d : diags) B3ED_ERROR("{}", d);  // ошибка во встроенном файле — баг сборки
    diags.clear();
    if (const auto file = keybindings_file()) {
        keymap_mtime_ = fs::modification_time(*file);
        std::error_code ec;
        if (std::filesystem::exists(*file, ec)) {
            auto text = fs::read_file(*file);
            const Status st =
                text ? k.load_json(*text, fs::to_utf8(*file), &registry_, diags, &contexts_)
                     : Status(text.error());
            if (!st) {
                // Синтаксическая ошибка: оставляем прежний кеймап целиком.
                report_problem(st.error().message);
                return;
            }
        }
    }
    keymap_ = std::move(k);
    for (const auto& d : diags) B3ED_WARN("{}", d);
    if (!diags.empty())
        report_problem(diags.front() +
                       (diags.size() > 1 ? std::format(" (+{} more)", diags.size() - 1) : ""));
    start_actions_.clear();
    for (const std::string_view cmd :
         {"app.new_file", "app.open_file", "app.open_folder", "app.command_palette"}) {
        if (const auto* info = registry_.find(cmd)) {
            const auto keys = keymap_.shortcut_for(cmd, {}, &contexts_);
            start_actions_.push_back({std::string(cmd), info->title, keys ? ui::display_keys(*keys) : ""});
        }
    }
    for (ui::EditorGroup* g : split_->groups()) g->set_start_actions(start_actions_);
    sidebar_key_ = {};  // подсказка дерева тоже показывает сочетание
}

// Перечитать settings.json, keybindings.json и menu.json (force — без проверки времени изменения).
void EditorApp::reload_config(bool force) {
    reload_themes();
    if (options_.settings_file) {
        const auto mtime = fs::modification_time(*options_.settings_file);
        if (force || mtime != settings_mtime_) {
            settings_mtime_ = mtime;
            report_settings_load(settings_->load_user_file(*options_.settings_file));
        }
    }
    if (const auto file = keybindings_file()) {
        if (force || fs::modification_time(*file) != keymap_mtime_) load_keymap();
    }
    if (const auto file = menu_file()) {
        const auto mtime = fs::modification_time(*file);
        if (force || mtime != menu_mtime_) {
            menu_mtime_ = mtime;
            load_menu();
        }
    }
#if B3ED_WITH_TOOLS
    if (const auto file = project_settings_file()) {
        const auto mtime = fs::modification_time(*file);
        if (force || mtime != project_settings_mtime_) {
            project_settings_mtime_ = mtime;
            report_settings_load(settings_->load_file(config::Layer::kProject, *file));
        }
    }
#endif
}

void EditorApp::report_problem(const std::string& message) {
    B3ED_WARN("{}", message);
    set_status(message, true);
}

void EditorApp::report_settings_load(const Status& st) {
    if (!st) {
        report_problem(st.error().message);
        return;
    }
    const auto diags = settings_->diagnostics();
    for (const auto& d : diags) B3ED_WARN("{}", d);
    if (!diags.empty())
        set_status(
            diags.front() + (diags.size() > 1 ? std::format(" (+{} more)", diags.size() - 1) : ""),
            true);
}

}  // namespace b3ed::app
