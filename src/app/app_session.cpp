// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/editor_app.hpp"

namespace b3ed::app {

// Сессия у каждой папки своя (и одна — у окна без папки); ведёт её одно окно.
// При запуске — сессия папки из аргументов, иначе последняя.
void EditorApp::start_session(const std::optional<std::filesystem::path>& folder_arg) {
    const auto state = fs::state_dir();
    if (!state) return;
    migrate_legacy_session(*state);
    std::optional<std::filesystem::path> folder = folder_arg;
    if (!folder_arg) {
        if (auto last = read_last_session(*state)) folder = std::move(*last);
    }
    auto lock = lock_session(*state, folder);
    if (!lock) {
        if (lock.error().code == fs::FileLock::kLockBusy) {
            B3ED_INFO(
                "the session of this folder is open in another b3ed window: this one runs without "
                "it");
        } else {
            B3ED_WARN("session disabled: {}", lock.error().message);
        }
        return;
    }
    attach_session(*state, folder, std::move(*lock));
    restore_session();
#if B3ED_WITH_TOOLS
    std::error_code ec;
    if (folder && !project_ && std::filesystem::is_directory(*folder, ec)) set_project(*folder);
#endif
}

Result<fs::FileLock> EditorApp::lock_session(const std::filesystem::path& state,
                                             const std::optional<std::filesystem::path>& folder) {
    const std::filesystem::path dir = session_dir(state, folder);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return fs::FileLock::try_lock(dir / "session.lock");
}

void EditorApp::attach_session(const std::filesystem::path& state,
                               const std::optional<std::filesystem::path>& folder,
                               fs::FileLock lock) {
    session_.reset();  // прежний писатель дописывает своё — и только потом отпускаем его блокировку
    session_lock_.emplace(std::move(lock));
    session_ =
        std::make_unique<SessionWriter>(session_dir(state, folder), [p = platform_] { p->wake(); });
    session_folder_ = folder;
    session_due_.reset();
    // Ключи текстов этого запуска не пересекаются с ключами прошлых.
    session_instance_ =
        std::format("{:x}", std::chrono::system_clock::now().time_since_epoch().count());
    if (const Status st = write_last_session(state, folder); !st)
        B3ED_WARN("{}", st.error().message);
}

// Открыли другую папку (или закрыли папку): текущее уходит в свою сессию (с несохранённым —
// hot exit), окно восстанавливает сессию новой папки, как его оставили.
#if B3ED_WITH_TOOLS
void EditorApp::switch_session(const std::optional<std::filesystem::path>& folder) {
    if (wait_for_session_restore([this, folder] { switch_session(folder); })) return;
    if (!session_) {
        if (folder)
            set_project(*folder);
        else
            clear_project();
        return;
    }
    const auto state = fs::state_dir();
    if (!state) return;
    const bool hot = settings_->get_bool("hot_exit");
    save_before_leaving();
    std::vector<Buffer*> saving_buffers;
    for (const auto& buffer : workspace_.buffers()) saving_buffers.push_back(buffer.get());
    if (defer_saves(saving_buffers, "switch_session", [this, folder] { switch_session(folder); }))
        return;
    if (!hot && workspace_.modified_count() > 0) {
        set_status(std::format("Save or close unsaved files before {} (hot_exit is off)",
                               folder ? "opening another folder" : "closing the folder"),
                   true);
        return;
    }
    auto lock = lock_session(*state, folder);
    if (!lock) {
        set_status(lock.error().code == fs::FileLock::kLockBusy
                       ? std::format("{} is open in another b3ed window",
                                     folder ? fs::to_utf8(folder->filename())
                                            : std::string("A window without a folder"))
                       : lock.error().message,
                   true);
        return;
    }
    if (const Status st = session_->save_now(capture_session()); !st) {
        report_problem(std::format("Cannot save the session: {}", st.error().message));
        return;
    }
    terminal_close();
    cancel_navigation();
    navigation_history_.clear();
    // Всё текущее уже в сессии: закрываем без вопросов.
    if (quick_->is_open() || menu_open_) close_overlay();
    if (layout_->find_panel().visible()) close_find();
    for (ui::EditorWidget* v : all_views()) close_view(*v, true);
    clear_project();
    workspace_.set_closed({});
    attach_session(*state, folder, std::move(*lock));
    restore_session();
    std::error_code ec;
    if (folder && !project_ && std::filesystem::is_directory(*folder, ec)) set_project(*folder);
    if (!folder) layout_->set_sidebar_visible(false);
    host_->set_focus(group_->active());
}

// Автосохранение при уходе (выход, другая папка): файл на диске — как видел пользователь.
#endif

void EditorApp::save_before_leaving() {
    for (const auto& b : workspace_.buffers()) {
        (void)b->check_disk_deletion();  // не зависим от доставки события перед выходом
        if (b->is_modified() && b->auto_save().enabled() && b->path() && !b->auto_save().paused())
            auto_save_buffer(*b);
    }
}

void EditorApp::touch_session() {
    if (session_ && !session_due_) session_due_ = Clock::now() + kSessionSaveDelay;
}

// Состояние окна для сессии (тексты — снапшоты, O(1)).
Session EditorApp::capture_session(bool keep_unsaved) const {
    const bool hot = keep_unsaved && settings_->get_bool("hot_exit");
    const bool remember = settings_->get_bool("remember_open_files");
    Session s;
    s.search_history = find_.history;
    const auto& panel = layout_->find_panel();
    if (panel.visible()) {
        const auto query = panel.query();
        const FindSession::HistoryDraft draft{
            query,
            panel.text(ui::FindPanel::Field::kReplace),
            panel.text(ui::FindPanel::Field::kWhere),
        };
        // Последний ввод сохраняется одним снимком, без накопления промежуточных префиксов.
        if (!query.pattern.empty() && find_.cleared_history != draft) {
            s.search_history.queries.remember(query);
            if (panel.field_visible(ui::FindPanel::Field::kReplace))
                s.search_history.replacements.remember(draft.replacement);
            if (ui::project_find(panel.mode()))
                s.search_history.locations.remember(draft.where);
        }
    }
#if B3ED_WITH_TOOLS
    if (remember && project_) s.folder = project_->root_path();
    s.sidebar_visible = remember && layout_->sidebar_visible();
    s.sidebar_width = layout_->sidebar_width() / window_->display_scale();
#endif
    std::unordered_map<const Buffer*, std::size_t> index;
    for (const auto& b : workspace_.buffers()) {
        const bool unsaved = hot && b->is_modified();
        // Служебные и справочные вкладки, приветствие — не восстанавливаются.
        const bool reference = !b->path() && !b->document().text().empty();
        if (b->scratch() || (!unsaved && (!remember || reference))) continue;
        SessionBuffer sb{.path = b->path()};
        if (const auto it = syntax_override_.find(b->id()); it != syntax_override_.end())
            sb.syntax = it->second;
        if (unsaved) {
            const Document& doc = b->document();
            sb.unsaved = SessionText{
                .key = std::format("{}-{}-{}", session_instance_, b->id(), doc.version()),
                .text = doc.snapshot(),
                .line_ending = doc.line_ending(),
                .encoding = doc.encoding(),
                .bom = doc.has_bom(),
                .disk_mtime = mtime_ticks(b->disk_mtime()),
                .disk_missing = b->disk_missing(),
                .disk_revision = b->disk_revision().value_or(""),
                .disk_digest = b->disk_digest(),
            };
        }
        index[b.get()] = s.buffers.size();
        s.buffers.push_back(std::move(sb));
    }
    const auto groups = split_->groups();
    for (std::size_t gi = 0; gi < groups.size(); ++gi) {
        const ui::EditorGroup* g = groups[gi];
        SessionGroup sg;
        for (const ui::EditorWidget* v : g->editors()) {
            const auto it = index.find(buffer_of(v));
            if (it == index.end()) continue;
            if (v == g->active()) sg.active = sg.views.size();
            const ui::EditorController& c = v->controller();
            const SelectionSet& sels = c.selections();
            sg.views.push_back({
                .buffer = it->second,
                .selections = {sels.begin(), sels.end()},
                .primary = sels.primary_index(),
                .scroll_row = c.scroll_y() / measurer_.line_height(),
                .scroll_column = c.scroll_x() / measurer_.cell_width(),
            });
        }
        if (g == group_) s.active_group = gi;
        s.groups.push_back(std::move(sg));
    }
    s.layout = to_session_layout(split_->shape());
    if (remember) s.recently_closed = workspace_.closed();
    prune_session(s);
    return s;
}

void EditorApp::restore_session() {
    find_.history = {};
    find_.cleared_history.reset();
    find_.scope_changed = {};
    find_.scope_buffer = 0;
    find_.scope = {};
    find_.seed = {};
    layout_->find_panel().set_in_selection(false);
    session_closed_while_loading_.clear();
    session_restore_guard_ = {};
    session_restore_guard_.guard = navigation_point();
    if (auto* buffer = active_buffer())
        session_restore_guard_.source_version = buffer->document().version();
    const auto state = fs::state_dir();
    if (!state) return;
    session_restorer_ = std::make_unique<SessionRestorer>(session_dir(*state, session_folder_),
                                                          [p = platform_] { p->wake(); });
    set_status("Restoring session…", false);
}

bool EditorApp::wait_for_session_restore(std::function<void()> action) {
    if (!session_restorer_) return false;
    session_restore_action_ = std::move(action);
    set_status("Waiting for session recovery…", false);
    return true;
}

void EditorApp::poll_session_restore() {
    if (!session_restorer_ || !session_restorer_->ready()) return;
    auto result = session_restorer_->take();
    if (!result) return;
    const bool merge =
        !navigation_current(session_restore_guard_) || !session_closed_while_loading_.empty();
    std::vector<bool> follow;
    follow.reserve(opening_.size());
    for (const auto& opening : opening_) follow.push_back(navigation_current(opening.guard));
    session_restorer_.reset();
    if (!*result) {
        session_.reset();
        session_due_.reset();
        report_problem("Session not restored: " + result->error().message +
                       "; session saving disabled to preserve recovery files");
    } else {
        apply_session_restore(std::move(**result), merge);
    }
    if (merge && initial_files_pending_) {
        initial_files_cancelled_ = true;
        std::erase_if(opening_, [](const auto& request) {
            if (!request.initial) return false;
            if (request.ticket) request.ticket->cancel();
            return true;
        });
    }
    if (!merge) {
        NavigationRequest guard;
        guard.guard = navigation_point();
        if (auto* buffer = active_buffer()) guard.source_version = buffer->document().version();
        for (std::size_t i = 0; i < opening_.size(); ++i)
            if (follow[i]) opening_[i].guard = guard;
    }
    if (const auto action = std::exchange(session_restore_action_, {})) action();
    touch_session();
    force_redraw_ = true;
}

void EditorApp::apply_session_restore(RestoredSession restored, bool merge) {
    for (const auto& warning : restored.warnings) B3ED_WARN("{}", warning);
    if (!restored.session) return;
    const Session& s = *restored.session;
    auto& changed = restored.changed;
    auto& warnings = restored.warnings;
    if (!merge) {
        find_.history = s.search_history;
#if B3ED_WITH_TOOLS
        if (s.folder) {
            std::error_code ec;
            if (std::filesystem::is_directory(*s.folder, ec)) set_project(*s.folder);
        }
        if (s.sidebar_width > 0)
            layout_->set_sidebar_width(static_cast<float>(s.sidebar_width) *
                                       window_->display_scale());
        layout_->set_sidebar_visible(s.sidebar_visible);
#endif
    }
    std::vector<Buffer*> buffers;
    buffers.reserve(restored.buffers.size());
    for (std::size_t i = 0; i < restored.buffers.size(); ++i)
        buffers.push_back(
            adopt_session_buffer(std::move(restored.buffers[i]), s.buffers[i], warnings));
    syntax_wait_ = false;
    if (merge) {
        for (auto* buffer : buffers)
            if (buffer && views_of(*buffer).empty())
                open_view(*buffer, group_->editors().size(), false);
    } else {
        restore_session_layout(s, buffers);
    }
    syntax_wait_ = true;
    for (auto* buffer : buffers)
        if (buffer) check_external_change(*buffer);
    B3ED_DEBUG("session restored: buffers={} merge={}", restored.buffers.size(), merge);
    if (!changed.empty()) {
        set_status(
            std::format(
                "{} changed on disk since the last session. Unsaved changes kept: {} reloads it "
                "(undo restores), {} overwrites it",
                changed.size() == 1 ? changed.front() : std::format("{} files", changed.size()),
                key_hint("app.revert_file"), key_hint("app.save")),
            true);
    } else if (!warnings.empty()) {
        report_problem(warnings.front() + (warnings.size() > 1
                                               ? std::format(" (+{} more)", warnings.size() - 1)
                                               : ""));
    }
}

Buffer* EditorApp::adopt_session_buffer(std::unique_ptr<Buffer> loaded, const SessionBuffer& saved,
                                        std::vector<std::string>& warnings) {
    if (!loaded) return nullptr;
    const bool closed =
        loaded->path() && std::ranges::any_of(session_closed_while_loading_, [&](const auto& path) {
            return same_file(path, *loaded->path());
        });
    Buffer* existing = loaded->path() ? workspace_.find(*loaded->path()) : nullptr;
    Buffer* buffer = nullptr;
    if (existing || closed) {
        if (!saved.unsaved) return closed ? nullptr : existing;
        const auto name = "Recovered " + loaded->name();
        buffer = &workspace_.add_recovered(std::move(loaded), name);
        warnings.push_back("Recovered changes kept in a separate tab: " + name);
    } else if (!loaded->path()) {
        const auto name = saved.path ? loaded->name() : std::string{};
        buffer = &workspace_.add_recovered(std::move(loaded), name);
    } else {
        buffer = &workspace_.add(std::move(loaded));
    }
    if (!saved.syntax.empty()) syntax_override_[buffer->id()] = saved.syntax;
    return buffer;
}

void EditorApp::restore_session_layout(const Session& s, std::span<Buffer* const> buffers) {
    const std::vector<ui::EditorGroup*> groups = split_->set_shape(to_split_shape(s.layout));
    for (std::size_t gi = 0; gi < groups.size() && gi < s.groups.size(); ++gi) {
        group_ = groups[gi];
        ui::EditorWidget* active = nullptr;
        const SessionGroup& sg = s.groups[gi];
        for (std::size_t vi = 0; vi < sg.views.size(); ++vi) {
            const SessionView& sv = sg.views[vi];
            Buffer* b = buffers[sv.buffer];
            if (!b) continue;
            ui::EditorWidget& view = open_view(*b, group_->editors().size());
            ui::EditorController& c = view.controller();
            if (!sv.selections.empty()) {
                SelectionSet sels(sv.selections, sv.primary);
                sels.clamp(c.document().text().size());
                c.set_selections(sels);
            }
            c.scroll_to(static_cast<float>(sv.scroll_column) * measurer_.cell_width(),
                        static_cast<float>(sv.scroll_row) * measurer_.line_height());
            if (vi == sg.active || !active) active = &view;
        }
        if (active) groups[gi]->activate(*active);
    }
    // Группы, чьи файлы не открылись, закрываются (последняя остаётся).
    for (ui::EditorGroup* g : split_->groups())
        if (g->empty() && split_->groups().size() > 1) split_->remove(*g);
    const auto now_groups = split_->groups();
    group_ = s.active_group < groups.size() &&
                     std::ranges::find(now_groups, groups[s.active_group]) != now_groups.end()
                 ? groups[s.active_group]
                 : now_groups.front();
    workspace_.set_closed(s.recently_closed);
    host_->set_focus(group_->active());
}

void EditorApp::zoom(int dir) {
    // Масштаб — временная поправка поверх font_size (настройку не переписывает).
    zoom_ = dir == 0 ? 0.0F : std::clamp(zoom_ + static_cast<float>(dir), -10.0F, 60.0F);
    reload_font();
    layout();
    if (ui::EditorController* c = active_editor()) c->reveal_primary();
}

void EditorApp::reload_font() {
    auto fonts = render::FontSet::load(settings_->get_string("font_face"), font_px());
    if (!fonts) {
        set_status(fonts.error().message, true);
        return;
    }
    fonts_ = std::move(*fonts);
    measurer_.set_fonts(fonts_);
    reload_interface_font();
    // Ширина символов изменилась — перенос и пределы прокрутки тоже.
    for (ui::EditorWidget* e : all_views()) e->controller().invalidate_layout();
    layout_->menu_bar().layout();
    force_redraw_ = true;
    reload_themes();
}

void EditorApp::reload_interface_font() {
    const auto family = settings_->get_string("ui_font_face");
    interface_fonts_.reset();
    if (family != "editor") {
        auto fonts = render::FontSet::load(family, font_px());
        if (fonts)
            interface_fonts_.emplace(std::move(*fonts));
        else
            B3ED_WARN("{}", fonts.error().message);
    }
    interface_measurer_.set_fonts(interface_fonts_ ? *interface_fonts_ : fonts_);
    if (quick_) quick_->input().controller().invalidate_layout();
    force_redraw_ = true;
}

void EditorApp::set_status(std::string text, bool error) {
    status_ = std::move(text);
    status_error_ = error;
    status_time_ = Clock::now();
    force_redraw_ = true;
}

void EditorApp::update_title() {
    const Buffer* b = active_buffer();
    std::string title;
    if (b) title = std::format("{}{} — ", b->is_modified() ? "● " : "", b->name());
#if B3ED_WITH_TOOLS
    if (project_) title += project_->root().name + " — ";
#endif
    title += "b3ed";
    if (title != title_) {
        title_ = std::move(title);
        window_->set_title(title_);
    }
}

}  // namespace b3ed::app
