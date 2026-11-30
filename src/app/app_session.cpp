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
    std::error_code ec;
    if (folder && !project_ && std::filesystem::is_directory(*folder, ec)) set_project(*folder);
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
void EditorApp::switch_session(const std::optional<std::filesystem::path>& folder) {
    const auto state = fs::state_dir();
    if (!state || !session_) return;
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
Session EditorApp::capture_session() const {
    const bool hot = settings_->get_bool("hot_exit");
    const bool remember = settings_->get_bool("remember_open_files");
    Session s;
    s.search_history = find_.history;
    const auto& panel = layout_->find_panel();
    if (panel.visible()) {
        const auto query = panel.query();
        const FindSession::HistoryDraft draft{
            query, panel.text(ui::FindPanel::Field::kReplace),
            panel.text(ui::FindPanel::Field::kWhere),
        };
        // Последний ввод сохраняется одним снимком, без накопления промежуточных префиксов.
        if (!query.pattern.empty() && find_.cleared_history != draft) {
            s.search_history.queries.remember(query);
            if (panel.mode() == ui::FindMode::kReplace) s.search_history.replacements.remember(draft.replacement);
            if (panel.mode() == ui::FindMode::kFindInFiles) s.search_history.locations.remember(draft.where);
        }
    }
    if (remember && project_) s.folder = project_->root_path();
    s.sidebar_visible = remember && layout_->sidebar_visible();
    s.sidebar_width = layout_->sidebar_width() / window_->display_scale();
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
            sg.views.push_back({.buffer = it->second,
                                .selections = {sels.begin(), sels.end()},
                                .primary = sels.primary_index(),
                                .scroll_row = c.scroll_y() / measurer_.line_height(),
                                .scroll_column = c.scroll_x() / measurer_.cell_width()});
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
    find_.scope_changed = {}; find_.scope_buffer = 0; find_.scope = {}; find_.seed = {};
    layout_->find_panel().set_in_selection(false);
    std::vector<std::string> warnings;
    auto loaded = session_->load(warnings);
    for (const auto& w : warnings) B3ED_WARN("{}", w);
    if (!loaded) {
        report_problem(std::format("Session not restored: {}", loaded.error().message));
        return;
    }
    if (!*loaded) return;
    const Session& s = **loaded;
    find_.history = s.search_history;
    if (s.folder) {
        std::error_code ec;
        if (std::filesystem::is_directory(*s.folder, ec)) set_project(*s.folder);
    }
    if (s.sidebar_width > 0)
        layout_->set_sidebar_width(static_cast<float>(s.sidebar_width) * window_->display_scale());
    layout_->set_sidebar_visible(s.sidebar_visible);

    std::vector<std::string> changed;
    std::vector<Buffer*> buffers;
    buffers.reserve(s.buffers.size());
    for (const SessionBuffer& sb : s.buffers)
        buffers.push_back(restore_buffer(sb, changed, warnings));

    syntax_wait_ = false;  // подсветку ждём только у видимых вкладок (ниже)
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
    syntax_wait_ = true;
    for (const ui::EditorGroup* g : groups) {
        if (const Buffer* b = buffer_of(g->active())) {
            if (const auto it = highlighters_.find(b->id()); it != highlighters_.end())
                (void)it->second->wait_ready(std::chrono::milliseconds(30));
        }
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

// Буфер из сессии: файл — с диска, несохранённое — правкой поверх. nullptr — не открылся.
Buffer* EditorApp::restore_buffer(const SessionBuffer& sb, std::vector<std::string>& changed,
                                  std::vector<std::string>& warnings) {
    Buffer* b = nullptr;
    if (sb.path) {
        std::error_code ec;
        if (!sb.unsaved && !std::filesystem::exists(*sb.path, ec))
            return nullptr;  // удалён — вкладку не воскрешаем
        auto opened = workspace_.open(*sb.path);
        if (!opened) {
            warnings.push_back(opened.error().message);
            return nullptr;
        }
        b = opened->buffer;
    } else {
        b = &workspace_.new_untitled();
    }
    if (!sb.syntax.empty()) syntax_override_[b->id()] = sb.syntax;
    if (const auto& u = sb.unsaved) {
        // Удаление между запусками тоже сохраняем. У нового именованного файла
        // disk_mtime отсутствовал изначально: автосоздание для него остаётся доступным.
        const bool missing = b->path() && (u->disk_missing || (u->disk_mtime && !b->disk_mtime()));
        // Новые сессии замечают замену с сохранённым mtime; старые читаются как раньше.
        const bool changed_on_disk = u->disk_revision
            ? b->disk_revision().value_or("") != *u->disk_revision
            : mtime_ticks(b->disk_mtime()) != u->disk_mtime;
        auto revision = u->disk_revision;
        // У старой конфликтной сессии исходная версия уже неизвестна. Метка,
        // которую не выдаёт fs::file_revision, сохраняет необходимость явного
        // решения и после миграции; текущее состояние диска не становится исходным.
        if (!revision && changed_on_disk) revision = "legacy-conflict1";
        if (const Status st =
                b->restore_unsaved(u->text.text(), u->line_ending, u->encoding, u->bom, missing,
                                   std::move(revision), u->disk_digest);
            !st) {
            warnings.push_back(std::format("{}: {}", b->name(), st.error().message));
        } else if (b->path() && b->is_modified() &&
                   (missing || changed_on_disk || b->changed_on_disk())) {
            (void)b->changed_on_disk();
            Buffer* target = b;
            if (defer_disk_action(std::span(&target, 1), [this, id = b->id()] {
                    if (auto* buffer = workspace_.find(id)) check_external_change(*buffer);
                }))
                return b;
            // Файл изменили, пока редактор был закрыт: правки сохраняем, перезапись — только явно.
            b->auto_save().on_disk_conflict();
            changed.push_back(b->name());
        }
    }
    return b;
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
    // Ширина символов изменилась — перенос и пределы прокрутки тоже.
    for (ui::EditorWidget* e : all_views()) e->controller().invalidate_layout();
    quick_->input().controller().invalidate_layout();
    layout_->menu_bar().layout();
    force_redraw_ = true;
    reload_themes();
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
    if (project_) title += project_->root().name + " — ";
    title += "b3ed";
    if (title != title_) {
        title_ = std::move(title);
        window_->set_title(title_);
    }
}

}  // namespace b3ed::app
