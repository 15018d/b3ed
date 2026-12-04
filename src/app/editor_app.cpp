// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/editor_app.hpp"

namespace b3ed::app {

EditorApp::EditorApp(platform::Platform& platform, platform::Window& window,
                     render::Renderer& renderer, render::FontSet fonts, config::Settings& settings,
                     GuiOptions options, StartupTrace trace, ThemeService& themes)
    : platform_(&platform),
      window_(&window),
      renderer_(&renderer),
      glyphs_(renderer),
      fonts_(std::move(fonts)),
      settings_(&settings),
      measurer_(fonts_, static_cast<int>(settings.get_int("tab_size"))),
      interface_measurer_(fonts_),
      clipboard_(platform),
      options_(std::move(options)),
      themes_(&themes),
      find_([p = &platform] { p->wake(); }),
      trace_(trace) {
    theme_ = ui::builtin_color_theme(settings_->get_string("color_theme")).colors;
    configured_theme_ = theme_;
    icon_theme_ = ui::builtin_icon_theme();
    icon_theme_.enabled = settings_->get_string("icon_theme") != "none";
    reload_interface_font();
    build_widgets();
    plugin_decorations_.on_changed = [this](std::uint64_t buffer) { refresh_plugin_decorations(buffer); };
    // Фоновые потоки будят цикл событий через Platform::wake (потокобезопасно).
    workspace_.set_file_verifier(std::make_shared<FileVerifier>([p = platform_] { p->wake(); }));
    file_reader_ = std::make_unique<FileReader>([p = platform_] { p->wake(); });
    file_saver_ = std::make_unique<FileSaver>([p = platform_] { p->wake(); });
    watcher_ = std::make_unique<platform::FileWatcher>([p = platform_] { p->wake(); });
#if B3ED_WITH_TOOLS
    index_ = std::make_unique<FileIndex>([p = platform_] { p->wake(); });
    search_ = std::make_unique<ProjectSearch>([p = platform_] { p->wake(); });
    git_ = std::make_unique<git::GitService>([p = platform_] { p->wake(); });
#endif
    plugins_ = std::make_unique<plugins::Service>([p = platform_] { p->wake(); });
#if B3ED_WITH_TOOLS
    language_loader_ = std::make_unique<plugins::LanguageService>([p = platform_] { p->wake(); });
    lsp_reload_specs();
#endif
    layout_->find_panel().on_query_changed = [this] { update_find(true); };
    layout_->find_panel().on_toggle_selection = [this] { toggle_find_selection(); };
    settings_changed_ = settings_->on_change().connect(
        [this](const std::vector<std::string>& keys) { apply_settings(keys); });
    if (options_.settings_file) settings_mtime_ = fs::modification_time(*options_.settings_file);
    configure_auto_save();
#if B3ED_WITH_TOOLS
    layout_->set_terminal_height(static_cast<float>(settings_->get_number("terminal_height")) * window_->display_scale());
    layout_->terminal().set_caret_blink(settings_->get_bool("caret_blink"));
#endif
    layout_->output_panel().on_hide = [this] { if (layout_->output_panel().form()) close_plugin_panel(); else hide_plugin_panel(); };
    layout_->output_panel().on_select = [this] { select_plugin_panel(); };
    layout_->document_panel().on_hide = [this] { hide_plugin_panel(true); };
    layout_->document_panel().on_select = [this] { select_plugin_panel(); };
    layout_->set_menu_bar_visible(settings_->get_bool("menu_bar"));
#if B3ED_WITH_TOOLS
    layout_->set_sidebar_width(static_cast<float>(settings_->get_int("sidebar_width")) *
                               window_->display_scale());

#endif
    const auto st = ui::register_editor_commands(registry_, [this] { return active_editor(); }, [this] {
        auto* view = group_->active(); return view ? &view->controller() : nullptr;
    });
    B3ED_VERIFY_MSG(st.has_value(), "editor commands registered twice");
    register_app_commands();
    register_contexts();
    load_keymap();
    load_menu();

    layout();
    // Сессия: папки из аргументов (последней), иначе — последняя сессия.
    std::optional<std::filesystem::path> folder_arg;
    for (const auto& path : options_.files) {
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec)) folder_arg = path;
    }
    if (!options_.no_session && !options_.screenshot) start_session(folder_arg);
    // Аргументы: файлы — вкладками (активна последняя), каталог — папкой проекта.
    for (const auto& path : options_.files) {
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec)) {
#if B3ED_WITH_TOOLS
            if (!project_ || !std::filesystem::equivalent(project_->root_path(), path, ec))
                set_project(path);
#else
            set_status("Cannot open a folder as a text file", true);
#endif
        } else {
            initial_active_path_ = path;
            open_file(path);
        }
    }
    for (auto& pending : opening_) {
        pending.initial = true;
        pending.guard.guard = navigation_point();
        if (auto* buffer = active_buffer())
            pending.guard.source_version = buffer->document().version();
    }
    initial_files_pending_ = !opening_.empty() || session_restorer_;
    if (ui::EditorWidget* e = group_->active())
        e->controller().scroll_to(0, options_.scroll_lines * measurer_.line_height());
    reload_plugins();
    host_->set_focus(group_->active());

    if (!initial_files_pending_)
        for (const std::string& cmd : options_.exec) run_exec(cmd);
    window_->start_text_input();
    after_events();
}

// Сообщение об ошибке в статус-баре (например, о проблеме в settings.json).
void EditorApp::show_error(std::string text) {
    set_status(std::move(text), true);
}

int EditorApp::run() {
    for (;;) {
        if (needs_redraw()) {
            draw();
            if (!first_frame_done_) {
                trace_.mark("first frame");
                first_frame_done_ = true;
            }
            if (options_.screenshot && saving_.empty() && !initial_files_pending_ &&
                opening_.empty() && reloading_.empty())
                return save_screenshot(*options_.screenshot);
            window_->swap_buffers();
        }
        auto ev = platform_->wait_event(next_timeout());
        while (ev) {
            handle(*ev);
            if (quit_) return 0;
            ev = platform_->poll_event();  // разбираем всю очередь перед отрисовкой
        }
        after_events();
        if (quit_) return 0;
    }
}

void EditorApp::handle(const platform::Event& ev) {
    using namespace platform;
    // Описание символа (hover) закрывается от любого нажатия — до кеймапа и виджетов (не от
    // отпускания: иначе его закрыло бы отпускание клавиш, которыми его вызвали).
#if B3ED_WITH_TOOLS
    if (hover_open_) {
        const auto* key = std::get_if<KeyEvent>(&ev);
        if ((key && key->down) || std::holds_alternative<TextInputEvent>(ev)) close_hover();
    }
#endif
    // Набор — повод для автодополнения (после пачки событий).
    if (const auto* t = std::get_if<TextInputEvent>(&ev)) typed_ += t->text;
    // Щелчок мимо всплывающих окон у каретки — закрыть их (щелчок идёт дальше, в редактор).
    if (const auto* m = std::get_if<MouseButtonEvent>(&ev); m && m->down) {
        const auto inside = [&](const ui::Widget* p) { return p && host_->has_popup(*p) && p->contains(m->x, m->y); };
#if B3ED_WITH_TOOLS
        if (!inside(hover_.get()) && !inside(completion_popup_.get()) && !inside(signature_popup_.get())) close_popups();
#else
        if (!inside(completion_popup_.get())) close_popups();
#endif
    }
    if (std::holds_alternative<KeyEvent>(ev) || std::holds_alternative<TextInputEvent>(ev) ||
        std::holds_alternative<MouseButtonEvent>(ev))
        host_->activity();
    // Действия пользователя меняют сессию (правки, курсоры, прокрутка, вкладки) — записать позже.
    if (std::holds_alternative<KeyEvent>(ev) || std::holds_alternative<TextInputEvent>(ev) ||
        std::holds_alternative<MouseButtonEvent>(ev) || std::holds_alternative<WheelEvent>(ev) ||
        std::holds_alternative<DropFileEvent>(ev) || std::holds_alternative<FileDialogEvent>(ev) ||
        std::holds_alternative<TextEditingEvent>(ev))
        touch_session();
    if (std::holds_alternative<CloseRequestEvent>(ev)) {
        request_quit();
    } else if (std::holds_alternative<ResizeEvent>(ev)) {  // размер или масштаб экрана
        if (std::abs(font_px() - fonts_.size_px()) > 0.01F) reload_font();
        layout();
        force_redraw_ = true;
    } else if (std::holds_alternative<ExposeEvent>(ev)) {
        force_redraw_ = true;
    } else if (const auto* f = std::get_if<FocusEvent>(&ev)) {
        on_window_focus(f->gained);
    } else if (const auto* k = std::get_if<KeyEvent>(&ev)) {
        on_key(*k);
    } else if (const auto* t = std::get_if<TextInputEvent>(&ev)) {
        host_->text(t->text);
    } else if (const auto* e = std::get_if<TextEditingEvent>(&ev)) {
        host_->text_editing(*e);
    } else if (const auto* m = std::get_if<MouseButtonEvent>(&ev)) {
        host_->mouse_button(*m);
    } else if (const auto* mm = std::get_if<MouseMoveEvent>(&ev)) {
        host_->mouse_move(*mm);
    } else if (std::holds_alternative<MouseLeaveEvent>(ev)) {
        host_->mouse_leave();
    } else if (const auto* w = std::get_if<WheelEvent>(&ev)) {
        host_->wheel(*w);
    } else if (const auto* d = std::get_if<DropFileEvent>(&ev)) {
        close_overlay();
        const std::filesystem::path path = fs::from_utf8(d->path);
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec)) {
#if B3ED_WITH_TOOLS
            open_folder(path);
#else
            show_error("Cannot open a folder as a text file");
#endif
        } else {
            open_file(path);
        }
    } else if (const auto* r = std::get_if<FileDialogEvent>(&ev)) {
        on_file_dialog(*r);
    }
}

void EditorApp::on_window_focus(bool gained) {
    if (gained) {
        // Фокус возвращается туда, где был; конфиг и файлы могли поправить снаружи.
        if (overlay_name() != "confirm_unsaved")
            host_->set_focus(focus_before_blur_ ? focus_before_blur_ : group_->active());
        focus_before_blur_ = nullptr;
        reload_config(false);
        if (settings_dialog_->visible()) settings_dialog_->refresh();
        // Страховка (и единственный способ без наблюдателя): что поменялось, пока нас не было.
#if B3ED_WITH_TOOLS
        if (project_) project_->refresh();
#endif
        index_dirty_ = true;
        for (const auto& b : workspace_.buffers()) check_external_change(*b);
#if B3ED_WITH_TOOLS
        git_refresh();  // коммит, checkout, git add в терминале
#endif
    } else {
        host_->cancel_mouse();
        cancel_tab_drag();
        pending_tree_drop_.reset();
        close_popups();
        // Без фокуса окна каретка не мигает (процессор спит) и не рисуется.
        // Поле настроек может смениться, пока окно неактивно; сам диалог живёт до выхода.
        focus_before_blur_ = settings_dialog_->visible() ? settings_dialog_.get() : host_->focus();
        host_->set_focus(nullptr);
        for (const auto& b : workspace_.buffers()) b->auto_save().on_window_blur(Clock::now());
    }
    force_redraw_ = true;
}

void EditorApp::on_key(const platform::KeyEvent& k) {
    if (settings_dialog_->visible()) settings_dialog_->refresh();
    const std::string pending = ui::format_keys(keymap_.pending());
    const ui::Keymap::Match m = keymap_.feed(k, &contexts_);
    switch (m.kind) {
        case ui::Keymap::Match::Kind::kPrefix:
            set_status(std::format("{} was pressed, waiting for the next key...",
                                   ui::display_keys(ui::format_keys(keymap_.pending()))),
                       false);
            break;
        case ui::Keymap::Match::Kind::kCommand:
            if (!pending.empty()) status_.clear();
            if (overlay_name() == "confirm_unsaved" &&
                !std::string_view(m.binding->command).starts_with("overlay."))
                break;
            if (settings_dialog_->visible()) {
                const std::string_view command = m.binding->command;
                // Модальное окно не передаёт глобальные действия документу под ним.
                const bool allowed =
                    command.starts_with("settings.") || command.starts_with("overlay.") ||
                    command.starts_with("editor.") || command == "app.open_settings" ||
                    command == "app.command_palette" || command == "app.open_menu" ||
                    command == "app.reload_config" || command == "app.cancel_tab_drag" ||
                    command == "app.quit";
                if (!allowed) break;
            }
            execute(m.binding->command, m.binding->args);
            break;
        case ui::Keymap::Match::Kind::kNone:
#if B3ED_WITH_TOOLS
            if (host_->focus() == &layout_->terminal() && !overlay_open()) {
                layout_->terminal().key(k);
                break;
            }
#endif
            if (m.cancelled_sequence)
                set_status(std::format("{} {} is not a command", ui::display_keys(pending),
                                       ui::display_keys(ui::format_chord({k.key, k.ch, k.mods}))),
                           true);
            break;
    }
}

// --exec: "имя", "имя {json-аргументы}" или "type:текст" (набор текста в элемент с фокусом).
void EditorApp::run_exec(std::string_view spec) {
    if (spec.starts_with("type:")) {
        if (!host_->focus() && group_->empty()) new_file();
        host_->text(spec.substr(5));
        return;
    }
    const std::size_t brace = spec.find('{');
    const std::string_view name = spec.substr(0, std::min(brace, spec.find(' ')));
    json::Object args;
    if (brace != std::string_view::npos) {
        auto parsed = json::parse(spec.substr(brace));
        if (!parsed || !parsed->as_object()) {
            set_status(std::format("--exec {}: invalid arguments", name), true);
            return;
        }
        args = *parsed->as_object();
    }
    execute(name, args);
}

// После пачки событий: отложенные действия, автосохранение, вкладки, дерево, заголовок, IME.
void EditorApp::after_events() {
    poll_session_restore();
    poll_saves();
    poll_reads();
    poll_disk_comparison();
    process_file_changes();
    quick_->poll();
    run_plugin_form_action();
#if B3ED_WITH_TOOLS
    // Пока Ctrl+P открыта, изменения папки и правил сразу обновляют её результаты.
    if (project_ && index_dirty_ && quick_->is_open() && quick_->name() == "goto_file") {
        index_->rebuild(project_->root_path(), file_filter_from_settings(*settings_));
        index_dirty_ = false;
        quick_->set_empty_text("Indexing files...");
        quick_->refresh();
    }
    // Индекс файлов готов — открытая Ctrl+P показывает полный список.
    if (index_->poll() && quick_->is_open() && quick_->name() == "goto_file") {
        quick_->set_empty_text("No matching files");
        quick_->refresh();
    }
#endif
    if (std::exchange(pending_overlay_accept_, false)) overlay_accept();  // выбор мышью
    settings_dialog_->dispatch_pending();
#if B3ED_WITH_TOOLS
    if (std::exchange(pending_goto_result_, false)) goto_result();  // двойной щелчок в результатах
#endif
    if (auto drop = std::exchange(pending_tab_drop_, std::nullopt))
        drop_tab(*drop->view, drop->target);
#if B3ED_WITH_TOOLS
    if (auto at = std::exchange(pending_context_menu_, std::nullopt))
        open_context_menu("context.sidebar", at->first, at->second);
    if (auto drop = std::exchange(pending_tree_drop_, std::nullopt))
        drop_tree_row(drop->first, drop->second);
#endif
    if (session_) {
        if (auto error = session_->take_error()) set_status("Session not saved: " + *error, true);
    }
    poll_themes();
    update_color_theme_preview();
    poll_plugins();
#if B3ED_WITH_TOOLS
    poll_language_catalog();
    terminal_poll();
    drain_project_search();
    poll_preview();
    git_poll();
    git_update(Clock::now());
    formatting_poll();
    lsp_poll();
#endif
    navigation_poll();
#if B3ED_WITH_TOOLS
    symbols_poll();
    workspace_edit_poll();
#endif
    poll_disk_actions();
#if B3ED_WITH_TOOLS
    code_actions_poll();
    lsp_flush();
#endif
    completion_after_events();
#if B3ED_WITH_TOOLS
    for (auto& [id, h] : highlighters_)
        (void)h->poll();  // готовый разбор → перерисовка через ревизию
#endif
    if (layout_->find_panel().visible())
        update_find(false);  // правки, другая вкладка — подсветка заново
    poll_find();
    // Вкладка потеряла фокус (палитра, другая вкладка, окно) — повод для on_focus_change.
    auto* focused_view = dynamic_cast<ui::EditorWidget*>(host_->focus());
    if (!buffer_of(focused_view)) focused_view = nullptr;         // поле ввода панели — не вкладка
    if (ui::EditorGroup* g = group_of(focused_view)) group_ = g;  // щелчок в другой сплит
    if (last_focused_view_ && last_focused_view_ != focused_view) {
        if (Buffer* b = buffer_of(last_focused_view_)) b->auto_save().on_editor_blur(Clock::now());
    }
    last_focused_view_ = focused_view;
    // Таймеры — после каждой пачки событий: пока мышь двигается (автопрокрутка),
    // таймаут ожидания может вообще не наступать.
    on_timers();
    // ● изменённых, имена после сохранения; акцент — у группы с фокусом (сравнение — внутри).
    for (ui::EditorGroup* g : split_->groups()) {
        g->refresh_tabs();
        g->tab_bar().set_focused_group(g == group_);
        const auto* buffer = buffer_of(g->active());
        using Notice = ui::EditorGroup::DiskNotice;
        auto notice = Notice::None;
        if (buffer && buffer->disk_missing()) notice = Notice::Deleted;
        else if (buffer && buffer->auto_save().conflict()) notice = Notice::Changed;
        g->set_disk_notice(notice);
    }
#if B3ED_WITH_TOOLS
    update_sidebar();
#endif
    update_watches();
    update_title();
    poll_plugin_changes();
    const ui::EditorController* active = active_editor();
    if (auto* w = dynamic_cast<ui::EditorWidget*>(host_->focus())) {
        const render::Rect c = w->caret_rect();
        window_->set_text_input_area(static_cast<int>(c.x), static_cast<int>(c.y),
                                     static_cast<int>(c.w), static_cast<int>(c.h));
    }
#if B3ED_WITH_TOOLS
    if (host_->focus() == &layout_->terminal()) {
        const auto caret = layout_->terminal().caret_rect();
        window_->set_text_input_area(static_cast<int>(caret.x), static_cast<int>(caret.y),
                                     static_cast<int>(caret.w), static_cast<int>(caret.h));
    }
#endif
    window_->set_mouse_cursor(host_->mouse_cursor());
    // Выделенный текст становится «первичным выделением» (поведение X11).
    if (!active) return;
    const Selection& p = active->selections().primary();
    if (!p.empty() && p.length() <= kMaxPrimarySelection &&
        (p != last_primary_ || active != last_primary_owner_)) {
        clipboard_.set_primary_text(active->document().text().substr(p.start(), p.length()));
        last_primary_ = p;
        last_primary_owner_ = active;
    }
}

// ---- таймеры: виджеты, автосохранение, сессия и сообщения
std::optional<std::chrono::milliseconds> EditorApp::next_timeout() const {
    std::optional<Clock::time_point> at = host_->next_tick();
    const auto earliest = [&](std::optional<Clock::time_point> t) {
        if (t && (!at || *t < *at)) at = t;
    };
#if B3ED_WITH_TOOLS
    for (const auto& server : lsp_servers_) earliest(server->client->next_deadline());
#endif
    earliest(workspace_.next_auto_save());
    if (!session_restorer_) earliest(session_due_);
#if B3ED_WITH_TOOLS
    earliest(git_diff_due_);
#endif
    if (!status_.empty()) earliest(status_time_ + (status_error_ ? kErrorStatusTtl : kStatusTtl));
#if B3ED_WITH_TOOLS
    earliest(git_blame_due_);
#endif
    if (!at) return std::nullopt;  // спим до события
    const auto now = Clock::now();
    if (*at <= now) return 0ms;
    return std::chrono::ceil<std::chrono::milliseconds>(*at - now);
}

void EditorApp::on_timers() {
    const auto now = Clock::now();
    host_->tick(now);
    for (const auto& b : workspace_.buffers())
        if (b->auto_save().due(now)) auto_save_buffer(*b);
    if (session_due_ && !session_restorer_ && now >= *session_due_) {
        session_due_.reset();
        session_->submit(capture_session());
    }
    if (!status_.empty() && now - status_time_ >= (status_error_ ? kErrorStatusTtl : kStatusTtl)) {
        status_.clear();
        force_redraw_ = true;
    }
}

bool EditorApp::needs_redraw() const {
    return force_redraw_ || host_->revision() != drawn_revision_;
}

void EditorApp::request_quit(bool discard) {
    if (overlay_name() == "confirm_unsaved") return;
    if (wait_for_session_restore([this, discard] { request_quit(discard); })) return;
    cancel_reads();
    std::vector<Buffer*> all;
    for (const auto& b : workspace_.buffers()) all.push_back(b.get());
    if (!discard && session_ && settings_->get_bool("hot_exit")) {
        // Hot exit: несохранённое уходит в сессию, спрашивать не о чем. Автосохранение —
        // как обычно при выходе (файл на диске совпадёт с тем, что видел пользователь).
        save_before_leaving();
        if (defer_saves(all, "quit", [this] { request_quit(); })) return;
        const Status st = session_->save_now(capture_session());
        if (st) {
            remember_last_session();
            quit_ = true;
            return;
        }
        // Не записали — правки не теряем молча: обычный вопрос о несохранённом.
        report_problem(std::format("Cannot save the session: {}", st.error().message));
    }
    const bool can_quit = discard || may_discard(all, [this](bool force) { request_quit(force); }, true);
    if (defer_saves(all, "quit", [this] { request_quit(); })) return;
    if (!can_quit) return;
    if (session_) {
        if (const Status st = session_->save_now(capture_session(!discard)); !st)
            B3ED_WARN("session not saved: {}", st.error().message);
        remember_last_session();
    }
    quit_ = true;
}

// Запуск без аргументов откроет сессию окна, закрытого последним.
void EditorApp::remember_last_session() {
    if (const auto state = fs::state_dir())
        if (const Status st = write_last_session(*state, session_folder_); !st)
            B3ED_WARN("{}", st.error().message);
}

void EditorApp::update_status_bar() {
    ui::EditorWidget* view = group_->active();
    const ui::EditorController* active = active_editor();
    // Ошибка редактора (например, «нечего вставлять») важнее общего сообщения.
    const bool editor_error = active && !active->last_error().empty();
    // Нет сообщения — диагностика языкового сервера под кареткой.
    std::string message = for_status_bar(editor_error ? active->last_error() : status_);
#if B3ED_WITH_TOOLS
    bool diag_error = false;
    if (message.empty()) {
        if (const LspDiagnostic* d = lsp_diagnostic_at_caret()) {
            message = d->message.substr(0, d->message.find('\n'));
            diag_error = d->severity == 0;
        }
    }
#else
    const bool diag_error = false;
#endif
    const bool error = editor_error || (status_.empty() ? diag_error : status_error_);
    if (!view) {
        layout_->status_bar().set("", message, {}, error);
        return;
    }
    ui::EditorController& c = view->controller();
    const Document& doc = c.document();
    const TextSnapshot& text = doc.text();
    const Selection& p = c.selections().primary();
    const std::size_t line = text.line_of_offset(p.head);
    // Колонка — визуальная (табы раскрыты), как в Sublime/VS Code.
    const std::string before = text.substr(text.line_start(line), p.head - text.line_start(line));
    const auto col = static_cast<std::size_t>(
                         std::lround(c.measurer().layout(before).width / measurer_.cell_width())) +
                     1;
    const IndentStyle& indent = c.options().indent;

    std::string left = std::format("Ln {}, Col {}", line + 1, col);
    if (c.selections().size() > 1) left += std::format("   {} cursors", c.selections().size());
    // Выделено — в символах (кодовых точках), а не в байтах UTF-8; большие — не считаем.
    if (!p.empty())
        left +=
            p.length() <= (std::size_t{1} << 20)
                ? std::format("   ({} selected)", utf8::length(text.substr(p.start(), p.length())))
                : std::format("   ({} bytes selected)", p.length());
    std::vector<ui::StatusBar::Field> fields;
    const auto* buffer = buffer_of(view);
#if B3ED_WITH_TOOLS
    std::string language = "Plain Text";
    if (const Buffer* b = buffer_of(view)) {
        if (const auto it = highlighters_.find(b->id()); it != highlighters_.end())
            language = std::string(it->second->language().spec().name);
    }
    // Blame текущей строки (git) — первым справа, не длиннее kMaxBlame символов.
    constexpr std::size_t kMaxBlame = 60;
    std::string blame = git_blame_text();
    if (utf8::length(blame) > kMaxBlame) {
        std::size_t cut = 0;
        for (std::size_t n = 0; n < kMaxBlame - 1; ++n) cut += utf8::decode(blame, cut).len;
        blame = blame.substr(0, cut) + "…";
    }
    if (const auto counts = lsp_status_counts(); !counts.empty()) fields.push_back({counts});
    if (!blame.empty()) fields.push_back({std::move(blame)});
#endif
    if (buffer && buffer->auto_save().enabled())
        fields.push_back({buffer->auto_save().conflict() ? "Auto Save paused" : "Auto Save"});
    if (c.word_wrap_active()) fields.push_back({"Wrap"});
    fields.push_back({std::format("{} {}", indent.use_tabs ? "Tabs" : "Spaces", indent.width)});
    if (settings_->get_bool("show_render_time")) fields.push_back({std::format("{:.1f} ms", frame_ms_)});
    fields.push_back({std::format("{}{}", to_string(doc.encoding()), doc.has_bom() ? " BOM" : "")});
    using StatusAction = ui::StatusBar::Action;
    fields.push_back({std::string(to_string(doc.line_ending())),
                      buffer && !doc.read_only() ? StatusAction::kLineEnding : StatusAction::kNone});
#if B3ED_WITH_TOOLS
    fields.push_back({std::move(language), buffer ? StatusAction::kSyntax : StatusAction::kNone});
#endif
    layout_->status_bar().set(std::move(left), std::move(message), std::move(fields), error);
}

void EditorApp::draw() {
    const auto t0 = Clock::now();
    update_status_bar();
    renderer_->begin_frame(window_->pixel_width(), window_->pixel_height(), theme_.background);
    ui::PaintContext ctx{.renderer = *renderer_,
                         .glyphs = glyphs_,
                         .measurer = interface_measurer_,
                         .theme = theme_,
                         .now = t0};
    host_->paint(ctx);
    renderer_->end_frame();
    drawn_revision_ = host_->revision();
    force_redraw_ = false;
    frame_ms_ = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

// Для статус-бара пути внутри каталога конфигурации сокращаются до имени файла
// ("settings.json: ...", "keybindings.json: ..."); в логе — полные пути.
std::string EditorApp::for_status_bar(std::string msg) const {
    if (options_.settings_file) {
        std::string dir = fs::to_utf8(options_.settings_file->parent_path());
        dir.push_back(static_cast<char>(std::filesystem::path::preferred_separator));
        for (std::size_t pos = msg.find(dir); pos != std::string::npos; pos = msg.find(dir, pos))
            msg.erase(pos, dir.size());
    }
    return msg;
}

int EditorApp::save_screenshot(const std::filesystem::path& path) const {
    const auto px = renderer_->read_pixels();
    const std::string png = render::encode_png(window_->pixel_width(), window_->pixel_height(), px);
    if (auto st = fs::write_file_atomic(path, png); !st) {
        B3ED_ERROR("{}", st.error().message);
        return 1;
    }
    B3ED_INFO("screenshot saved: {}", fs::to_utf8(path));
    return 0;
}

}  // namespace b3ed::app
