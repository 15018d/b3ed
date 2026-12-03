// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Результаты чтения применяет UI. Позднее открытие не меняет выбранное место,
// Reload сверяет версию документа, формат, путь и последнюю версию файла.
#include "app/editor_app.hpp"

namespace b3ed::app {
void EditorApp::compare_with_disk(Buffer* buffer) {
    if (!buffer || !buffer->path() || buffer->disk_missing()) return;
    if (disk_comparison_) disk_comparison_->ticket->cancel();
    disk_comparison_.reset();
    auto ticket = file_reader_->submit(*buffer->path(), std::nullopt, buffer->document().save_snapshot());
    if (!ticket) {
        report_problem("Too many pending file reads");
        return;
    }
    disk_comparison_ = DiskComparison{buffer->id(), *buffer->path(), buffer->document().version(),
                                      std::move(ticket)};
    set_status("Reading disk version…", false);
}

void EditorApp::poll_disk_comparison() {
    if (!disk_comparison_ || !disk_comparison_->ticket->ready()) return;
    const auto pending = std::exchange(disk_comparison_, std::nullopt);
    auto result = pending->ticket->take();
    const auto* source = active_buffer();
    if (!source || source->id() != pending->id || source->path() != pending->path || overlay_open()) return;
    if (source->document().version() != pending->version) {
        set_status("Document changed during comparison. Run Compare with Disk again.", true);
        return;
    }
    if (!result) return;
    if (!*result) {
        report_problem(result->error().message);
        return;
    }
    if (!(*result)->buffer->disk_revision()) {
        report_problem("The file no longer exists on disk");
        return;
    }
    const auto name = std::format("Compare with Disk — {}", source->name());
    auto& view = workspace_.new_untitled((*result)->comparison);
    view.set_scratch(true);
    view.set_display_name(name);
    view.document().set_read_only(true);
    open_view(view);
    set_status({}, false);
}


// Открыть файл (уже открытый — переключиться на его вкладку).
void EditorApp::open_file(const std::filesystem::path& path, std::function<void()> on_open) {
    std::vector<Buffer*> saving_buffers;
    if (!workspace_.find(path))
        for (const auto& [id, saving] : saving_)
            if (same_file(saving.intent.destination, path) ||
                (saving.next && same_file(saving.next->intent.destination, path)))
                if (auto* buffer = workspace_.find(id)) saving_buffers.push_back(buffer);
    NavigationRequest guard;
    guard.guard = navigation_point();
    if (guard.guard)
        if (const auto* source = workspace_.find(guard.guard->buffer))
            guard.source_version = source->document().version();
    if (defer_saves(saving_buffers, "open:" + fs::to_utf8(path), [this, path, guard, on_open] {
            if (navigation_current(guard)) open_file(path, on_open);
        }))
        return;
    if (auto* existing = workspace_.find(path)) {
        if (!activate_existing_view(*existing)) open_view(*existing);
        if (on_open) on_open();
        return;
    }
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    if (error) {
        report_problem(error.message());
        return;
    }
    const auto destination = absolute.lexically_normal();
    for (auto& pending : opening_)
        if (same_file(pending.path, destination)) {
            pending.guard = std::move(guard);
            pending.initial = false;
            pending.on_open = std::move(on_open);
            return;
        }
    if (opening_.size() >= 128) {
        report_problem("Too many pending file opens");
        return;
    }
    opening_.push_back({
        destination,
        std::move(guard),
        file_reader_->submit(destination),
        false,
        std::move(on_open),
    });
    set_status(std::format("Opening {}…", fs::to_utf8(destination.filename())), false);
}

void EditorApp::cancel_reload(std::uint64_t id) {
    const auto found = reloading_.find(id);
    if (found == reloading_.end()) return;
    if (found->second.ticket) found->second.ticket->cancel();
    reloading_.erase(found);
    if (auto* buffer = workspace_.find(id); buffer && buffer->is_modified())
        buffer->auto_save().on_edit(Clock::now());
}

void EditorApp::cancel_reads() {
    const bool pending_read = !opening_.empty() || !reloading_.empty() || disk_comparison_.has_value();
    if (disk_comparison_) {
        disk_comparison_->ticket->cancel();
        disk_comparison_.reset();
    }
    for (const auto& pending : opening_)
        if (pending.ticket) pending.ticket->cancel();
    if (!opening_.empty()) initial_files_cancelled_ = initial_files_pending_;
    opening_.clear();
    while (!reloading_.empty()) cancel_reload(reloading_.begin()->first);
    if (pending_read) {
        set_status("Loading cancelled", false);
        force_redraw_ = true;
    }
}

void EditorApp::request_reload(Buffer& buffer, bool automatic) {
    if (!buffer.path() || (automatic && (buffer.is_modified() || reloading_.contains(buffer.id()))))
        return;
    cancel_reload(buffer.id());
    const auto source = buffer.reload_source();
    const auto path = *buffer.path();
    auto ticket = file_reader_->submit(path, source);
    reloading_.emplace(buffer.id(), ReadingBuffer{path, source, automatic, std::move(ticket)});
    buffer.auto_save().wait_for_io();
    if (!automatic) set_status(std::format("Reloading {}…", buffer.name()), false);
}

void EditorApp::poll_open_files() {
    while (!opening_.empty()) {
        if (session_restorer_ && opening_.front().initial) {
            const auto interactive = std::ranges::find_if(
                opening_, [](const auto& request) { return !request.initial; });
            if (interactive == opening_.end()) break;
            std::rotate(opening_.begin(), interactive, std::next(interactive));
        }
        auto& front = opening_.front();
        if (!navigation_current(front.guard)) {
            if (front.ticket) front.ticket->cancel();
            opening_.erase(opening_.begin());
            if (initial_files_pending_) initial_files_cancelled_ = true;
            continue;
        }
        if (!front.ticket) front.ticket = file_reader_->submit(front.path);
        if (!front.ticket || !front.ticket->ready()) break;
        const auto pending = std::move(front);
        opening_.erase(opening_.begin());
        auto result = pending.ticket->take();
        if (!result) continue;
        if (!*result) {
            report_problem(result->error().message);
            continue;
        }
        auto& reply = **result;
        Buffer* buffer = workspace_.find(pending.path);
        if (!buffer) {
            const auto revision = fs::file_revision(pending.path);
            if (!revision || *revision != reply.buffer->disk_revision()) {
                report_problem("File changed while opening; open it again");
                continue;
            }
            buffer = &workspace_.add(std::move(reply.buffer));
        }
        // Все запросы одного выбора файлов следуют за нашей активацией, но
        // изменения контекста пользователя сохраняют свою исходную защиту.
        std::vector<bool> follow;
        follow.reserve(opening_.size());
        for (const auto& other : opening_) follow.push_back(navigation_current(other.guard));
        if (!activate_existing_view(*buffer)) open_view(*buffer);
        NavigationRequest guard;
        guard.guard = navigation_point();
        guard.source_version = buffer->document().version();
        for (std::size_t i = 0; i < opening_.size(); ++i)
            if (follow[i]) opening_[i].guard = guard;
        if (!buffer->load_warning().empty())
            report_problem(buffer->load_warning());
        else
            set_status({}, false);
        force_redraw_ = true;
        if (pending.on_open) pending.on_open();
    }
    finish_initial_files();
}

void EditorApp::finish_initial_files() {
    if (!initial_files_pending_ || !opening_.empty() || session_restorer_) return;
    initial_files_pending_ = false;
    if (initial_files_cancelled_) return;
    if (initial_active_path_)
        if (const auto* buffer = workspace_.find(*initial_active_path_))
            (void)activate_existing_view(*buffer);
    if (auto* view = group_->active())
        view->controller().scroll_to(0, options_.scroll_lines * measurer_.line_height());
    for (const auto& command : options_.exec) run_exec(command);
    force_redraw_ = true;
}

void EditorApp::poll_reads() {
    poll_open_files();
    for (auto it = reloading_.begin(); it != reloading_.end();) {
        auto& pending = it->second;
        auto* buffer = workspace_.find(it->first);
        if (!buffer || !buffer->path() || *buffer->path() != pending.path ||
            buffer->document().version() != pending.source.version ||
            buffer->document().encoding() != pending.source.snapshot.encoding ||
            buffer->document().has_bom() != pending.source.snapshot.bom ||
            buffer->document().line_ending() != pending.source.snapshot.line_ending) {
            const auto id = it->first;
            ++it;
            cancel_reload(id);
            if (buffer) set_status("Reload cancelled: document changed; changes kept", false);
            continue;
        }
        if (!pending.ticket) pending.ticket = file_reader_->submit(pending.path, pending.source);
        if (!pending.ticket || !pending.ticket->ready()) {
            ++it;
            continue;
        }
        const auto request = std::move(pending);
        it = reloading_.erase(it);
        auto result = request.ticket->take();
        if (!result) continue;
        if (!*result) {
            if (buffer->is_modified()) buffer->auto_save().on_edit(Clock::now());
            set_status(result->error().message, true);
            continue;
        }
        const auto& reply = **result;
        if (!reply.reload) continue;
        if (const auto status = buffer->finish_reload(*reply.reload, *reply.buffer); !status) {
            if (buffer->is_modified()) buffer->auto_save().on_edit(Clock::now());
            set_status(status.error().message, true);
        } else {
            set_status(
                request.automatic
                    ? std::format("Reloaded {}: changed on disk", buffer->name())
                    : std::format("Reverted {} to the file on disk (undo restores your changes)",
                                  buffer->name()),
                false);
            if (!buffer->load_warning().empty()) report_problem(buffer->load_warning());
        }
        touch_session();
        force_redraw_ = true;
    }
}
}  // namespace b3ed::app
