// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/editor_app.hpp"

namespace b3ed::app {

// ---- внешние изменения файлов (наблюдатель; без него — при возврате фокуса)
void EditorApp::process_file_changes() {
    auto changes = watcher_->take_changes();
    if (changes.empty()) return;
    std::set<std::filesystem::path> dirs;
    bool overflow = false;
    for (const platform::FileChange& c : changes) {
        if (c.kind == platform::FileChange::Kind::kOverflow) {
            overflow = true;
            continue;
        }
#if B3ED_WITH_TOOLS
        if (c.dir.filename() == ".git") {  // git add, коммит, checkout — исходники для отметок другие
            git_refresh();
            continue;
        }
#endif
        if (!fs::AtomicFile::is_temporary_name(c.name)) {
            dirs.insert(c.dir);
#if B3ED_WITH_TOOLS
            if (const auto file = project_settings_file(); file && c.dir == file->parent_path())
                reload_config(false);
            if (c.kind != platform::FileChange::Kind::kModified || c.name == ".gitignore")
                index_dirty_ = true;
#endif
        }
        if (Buffer* b = workspace_.find(c.dir / fs::from_utf8(c.name))) check_external_change(*b);
    }
    if (overflow) {  // событий было слишком много — перечитать всё
#if B3ED_WITH_TOOLS
        index_dirty_ = true;
        if (project_) project_->refresh();
#endif
        for (const auto& b : workspace_.buffers()) check_external_change(*b);
        return;
    }
#if B3ED_WITH_TOOLS
    if (project_)
        for (const auto& d : dirs) project_->refresh_directory(d);
    if (!dirs.empty()) git_request_status();  // цвета дерева
#endif
}

// Файл изменён снаружи: без несохранённых правок — перечитать (как Sublime/VS Code);
// с правками — ничего не терять: предупредить, автосохранение на паузе.
void EditorApp::check_external_change(Buffer& b) {
    if (saving_.contains(b.id()) || reloading_.contains(b.id())) return;
    if (b.check_disk_deletion()) {
        touch_session();  // даже без ввода резервная копия должна сохранить исчезнувший файл
        set_status(std::format("{} was deleted on disk; {} saves it again", b.name(),
                               key_hint("app.save")),
                   true);
        return;
    }
    if (!b.changed_on_disk()) return;  // наше собственное сохранение или ничего не изменилось
    Buffer* target = &b;
    if (defer_disk_action(std::span(&target, 1), [this, id = b.id()] {
            if (auto* buffer = workspace_.find(id)) check_external_change(*buffer);
        }))
        return;
    if (!b.is_modified()) {
        request_reload(b, true);
        return;
    }
    b.auto_save().on_disk_conflict();
    set_status(std::format("{} changed on disk. Unsaved changes kept: {} reloads it (undo "
                           "restores), {} overwrites it",
                           b.name(), key_hint("app.revert_file"), key_hint("app.save")),
               true);
}

bool EditorApp::defer_disk_action(std::span<Buffer* const> buffers, std::function<void()> action,
                                 std::string owner) {
    std::vector<std::shared_ptr<FileVerifier::Ticket>> tickets;
    for (const auto* buffer : buffers)
        if (auto ticket = buffer->disk_verification()) tickets.push_back(std::move(ticket));
    if (tickets.empty()) return false;
    if (disk_actions_.size() >= 128) {
        show_error("Too many pending file verifications");
        return true;
    }
    disk_actions_.push_back({std::move(tickets), std::move(action), std::move(owner)});
    platform_->wake();  // результат мог быть готов ещё до добавления callback
    return true;
}

void EditorApp::poll_disk_actions() {
    auto actions = std::exchange(disk_actions_, {});
    for (auto& action : actions) {
        if (std::ranges::all_of(action.tickets, [](const auto& ticket) { return ticket->ready(); }))
            action.apply();
        else
            disk_actions_.push_back(std::move(action));
    }
}

void EditorApp::revert_file() {
    Buffer* b = active_buffer();
    if (!b || !b->path()) return;
    if (defer_saves(
            {b}, std::format("revert:{}", b->id()),
            [this, id = b->id()] {
                if (auto* buffer = workspace_.find(id)) request_reload(*buffer, false);
            },
            true))
        return;
    request_reload(*b, false);
}

// Наблюдаем загруженные каталоги дерева и каталоги открытых файлов.
void EditorApp::update_watches() {
    if (!watcher_->available()) return;
    std::vector<std::filesystem::path> dirs;
    for (const auto& b : workspace_.buffers())
        if (b->path()) dirs.push_back(b->path()->parent_path());
#if B3ED_WITH_TOOLS
    for (auto& d : git_watch_dirs()) dirs.push_back(std::move(d));
    WatchKey key{project_.get(), project_ ? project_->revision() : 0, dirs};
#else
    WatchKey key{nullptr, 0, dirs};
#endif
    if (key == watch_key_) return;
    watch_key_ = std::move(key);
#if B3ED_WITH_TOOLS
    if (project_)
        for (auto& d : project_->loaded_directories()) dirs.push_back(std::move(d));
#endif
    std::ranges::sort(dirs);
    dirs.erase(std::ranges::unique(dirs).begin(), dirs.end());
    for (const auto& w : watcher_->watched())
        if (!std::ranges::binary_search(dirs, w)) watcher_->unwatch(w);
    for (const auto& d : dirs) (void)watcher_->watch(d);
}

// ---- файловые диалоги: системный (по настройке) или встроенный
std::filesystem::path EditorApp::dialog_start_dir() const {
    if (const Buffer* b = active_buffer(); b && b->path()) return b->path()->parent_path();
#if B3ED_WITH_TOOLS
    if (project_) return project_->root_path();
#endif
    std::error_code ec;
    auto cwd = std::filesystem::current_path(ec);
    return ec ? fs::home_dir().value_or("/") : cwd;
}

platform::FileDialogKind EditorApp::native_kind(ui::PathPickerMode mode) {
    switch (mode) {
        case ui::PathPickerMode::kOpenFile:
            return platform::FileDialogKind::kOpenFile;
        case ui::PathPickerMode::kOpenFolder:
            return platform::FileDialogKind::kOpenFolder;
        case ui::PathPickerMode::kSaveFile:
            break;
    }
    return platform::FileDialogKind::kSaveFile;
}

// Имя, предлагаемое «Сохранить как»: текущее имя файла или «untitled.txt».
std::string EditorApp::suggested_name(ui::PathPickerMode mode, const Buffer* b) {
    if (mode != ui::PathPickerMode::kSaveFile) return {};
    if (b && b->path()) return b->name();
    return "untitled.txt";
}

void EditorApp::show_file_dialog(ui::PathPickerMode mode, const Buffer* target,
                                 std::function<void()> saving_started) {
    const Buffer* b = target ? target : active_buffer();
    const std::string suggested = suggested_name(mode, b);
    const std::filesystem::path start = dialog_start_dir();
    if (settings_->get_string("file_dialogs") == "native" && !native_dialogs_failed_) {
        platform::FileDialogRequest request;
        request.kind = native_kind(mode);
        request.id = ++dialog_id_;
        request.default_location =
            fs::to_utf8(suggested.empty() ? start : start / fs::from_utf8(suggested));
        request.allow_many = mode == ui::PathPickerMode::kOpenFile;
        pending_dialog_ = PendingDialog{request.id, mode, b ? b->id() : 0, std::move(saving_started)};
        platform_->show_file_dialog(*window_, request);
        return;
    }
    show_builtin_dialog(mode, start, suggested, b ? b->id() : 0, std::move(saving_started));
}

void EditorApp::show_builtin_dialog(ui::PathPickerMode mode, const std::filesystem::path& start,
                                    const std::string& suggested, std::uint64_t buffer_id,
                                    std::function<void()> saving_started) {
    show_quick_panel(ui::make_path_picker(
        {.mode = mode,
         .start_dir = start,
         .suggested_name = suggested,
         .filter = file_filter_from_settings(*settings_),
         .wake = [p = platform_] { p->wake(); },
        },
        [this, mode, buffer_id, saving_started = std::move(saving_started)](std::filesystem::path path) {
            defer([this, mode, buffer_id, path = std::move(path), saving_started] {
                dialog_result(mode, buffer_id, {path}, saving_started);
            });
        },
        [this](const std::string& text) { quick_->set_query(text); }));
}

void EditorApp::on_file_dialog(const platform::FileDialogEvent& r) {
    if (!pending_dialog_ || pending_dialog_->id != r.id) return;  // устаревший ответ
    const PendingDialog d = pending_dialog_.value();
    pending_dialog_.reset();
    if (!r.error.empty()) {
        // Системного диалога нет (нет портала, zenity) — встроенный, и больше не пробуем.
        B3ED_INFO("native file dialog unavailable ({}), using the built-in one", r.error);
        native_dialogs_failed_ = true;
        show_builtin_dialog(d.mode, dialog_start_dir(),
                            suggested_name(d.mode, workspace_.find(d.buffer_id)), d.buffer_id, d.saving_started);
        return;
    }
    std::vector<std::filesystem::path> paths;
    paths.reserve(r.paths.size());
    for (const std::string& p : r.paths) paths.push_back(fs::from_utf8(p));
    if (!paths.empty()) dialog_result(d.mode, d.buffer_id, paths, d.saving_started);
}

void EditorApp::dialog_result(ui::PathPickerMode mode, std::uint64_t buffer_id,
                              const std::vector<std::filesystem::path>& paths,
                              const std::function<void()>& saving_started) {
    switch (mode) {
        case ui::PathPickerMode::kOpenFile:
            for (const auto& p : paths) open_file(p);
            break;
        case ui::PathPickerMode::kOpenFolder:
#if B3ED_WITH_TOOLS
            open_folder(paths.front());
#else
            show_error("Cannot open a folder as a text file");
#endif
            break;
        case ui::PathPickerMode::kSaveFile: {
            Buffer* b = workspace_.find(buffer_id);
            if (!b) {
                set_status("The file was closed before saving", true);
                return;
            }
            if (const Buffer* other = workspace_.find(paths.front()); other && other != b) {
                set_status(std::format("{} is open in another tab: close it first", other->name()),
                           true);
                return;
            }
            if (request_save(*b, paths.front(), true, false) && saving_started) saving_started();
            break;
        }
    }
}

void EditorApp::configure_auto_save() {
    const auto mode =
        AutoSave::parse_mode(settings_->get_string("auto_save")).value_or(AutoSave::Mode::kOff);
    const bool changed_mode = mode != workspace_.auto_save_mode();
    workspace_.configure_auto_save(
        mode, std::chrono::milliseconds(settings_->get_int("auto_save_delay")));
    if (changed_mode) {
        for (auto it = saving_.begin(); it != saving_.end();) {
            if (it->second.next && it->second.next->intent.automatic) it->second.next.reset();
            it->second.auto_after.reset();
            if (it->second.intent.automatic) {
                if (it->second.ticket) {
                    it->second.ticket->cancel();
                } else if (it->second.next && !it->second.next->intent.automatic) {
                    it->second.intent = std::move(it->second.next->intent);
                    it->second.snapshot = std::move(it->second.next->snapshot);
                    it->second.next.reset();
                    const auto* buffer = workspace_.find(it->first);
                    it->second.policy.protect_source =
                        buffer && buffer->path() &&
                        same_file(*buffer->path(), it->second.intent.destination);
                } else {
                    it = saving_.erase(it);
                    continue;
                }
            }
            ++it;
        }
    }
    force_redraw_ = true;  // индикатор в строке состояния
}

// Успешное автосохранение молчит; конфликт и ошибка — одно сообщение.
void EditorApp::report_auto_save(const Buffer::AutoSaveOutcome& outcome) {
    if (!outcome.message.empty()) set_status(outcome.message, true);
}

// Записать настройку в settings.json (сохраняя комментарии) и применить. false — ошибка.
bool EditorApp::write_setting(std::string_view key, const json::Value& value) {
    if (options_.settings_file) {
        if (auto st = config::write_user_setting(*options_.settings_file, key, value); !st) {
            set_status(st.error().message, true);
            return false;
        }
        reload_config(true);
    } else if (auto st = settings_->set(config::Layer::kUser, key, value); !st) {
        set_status(st.error().message, true);
        return false;
    }
    return true;
}

void EditorApp::toggle_auto_save() {
    const bool enable = workspace_.auto_save_mode() == AutoSave::Mode::kOff;
    if (!write_setting("auto_save", json::Value(enable ? "after_delay" : "off"))) return;
    if ((workspace_.auto_save_mode() != AutoSave::Mode::kOff) !=
        enable) {  // перекрыто, например, командной строкой
        set_status("Auto Save: the setting is overridden", true);
        return;
    }
    set_status(enable ? std::format("Auto Save on: {} ms after the last edit",
                                    settings_->get_int("auto_save_delay"))
                      : std::string("Auto Save off"),
               false);
}

}  // namespace b3ed::app
