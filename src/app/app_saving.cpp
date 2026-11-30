// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Очередь сохранений и продолжения действий после записи. Document, буферы,
// сигналы и состояние окна изменяются только здесь, в основном потоке.
#include "app/editor_app.hpp"

namespace b3ed::app {
void EditorApp::save() {
    Buffer* b = active_buffer();
    if (!b) return;
    if (const auto found = saving_.find(b->id()); found != saving_.end()) {
        auto intent = found->second.intent;
        if (found->second.next && !found->second.next->intent.automatic)
            intent = found->second.next->intent;
        (void)request_save(*b, intent.destination, intent.save_as, false);
        return;
    }
    if (!b->path()) {  // безымянный — спросить имя
        show_file_dialog(ui::PathPickerMode::kSaveFile);
        return;
    }
    (void)request_save(*b, *b->path(), false, false);
}

void EditorApp::save_as() {
    if (active_buffer()) show_file_dialog(ui::PathPickerMode::kSaveFile);
}

void EditorApp::save_all() {
    std::vector<Buffer*> targets;
    targets.reserve(workspace_.buffers().size());
    std::size_t untitled = 0;
    for (const auto& b : workspace_.buffers()) {
        if (!b->is_modified()) continue;
        if (!b->path()) {
            if (const auto found = saving_.find(b->id()); found != saving_.end()) {
                auto intent = found->second.intent;
                if (found->second.next && !found->second.next->intent.automatic)
                    intent = found->second.next->intent;
                if (!request_save(*b, intent.destination, intent.save_as, false)) return;
                targets.push_back(b.get());
                continue;
            }
            ++untitled;
            continue;
        }
        if (!request_save(*b, *b->path(), false, false)) return;
        targets.push_back(b.get());
    }
    std::vector<std::uint64_t> ids;
    ids.reserve(targets.size());
    for (const auto* buffer : targets) ids.push_back(buffer->id());
    const auto report = [this, ids, untitled] {
        for (const auto id : ids)
            if (const auto error = save_errors_.find(id); error != save_errors_.end()) {
                set_status(error->second, true);
                return;
            }
        set_status(untitled ? std::format("Saved {} files; {} untitled — use {} in their tabs",
                                          ids.size(), untitled, key_hint("app.save_as"))
                            : std::format("Saved {} files", ids.size()),
                   untitled != 0);
    };
    if (!defer_saves(targets, "save_all", report)) report();
}

void EditorApp::auto_save_buffer(Buffer& buffer) {
    if (reloading_.contains(buffer.id())) {
        buffer.auto_save().wait_for_io();
        return;
    }
    const auto version = buffer.document().version();
    const auto mode = buffer.auto_save().mode();
    if (saving_.contains(buffer.id())) {
        if (buffer.path())
            (void)request_save(buffer, *buffer.path(), false, true);
        else
            buffer.auto_save().wait_for_io();
        return;
    }
    const auto checked = buffer.check_auto_save(Clock::now(), composing(buffer));
    if (checked.result == Buffer::AutoSaveResult::kReady && buffer.path())
        (void)request_save(buffer, *buffer.path(), false, true);
    else
        report_auto_save(checked);
    Buffer* target = &buffer;
    (void)defer_disk_action(std::span(&target, 1), [this, id = buffer.id(), version, mode] {
        if (auto* current = workspace_.find(id); current && current->auto_save().enabled() &&
                                                 current->auto_save().mode() == mode &&
                                                 current->document().version() == version) {
            const auto due = current->auto_save().deadline();
            if (!due || *due <= Clock::now()) auto_save_buffer(*current);
        }
    });
}

bool EditorApp::request_save(Buffer& buffer, const std::filesystem::path& destination, bool save_as,
                             bool automatic, std::optional<DocumentSnapshot> snapshot) {
    cancel_reload(buffer.id());
    std::error_code error;
    const auto absolute = std::filesystem::absolute(destination, error);
    if (error) {
        set_status(error.message(), true);
        return false;
    }
    SaveIntent intent{absolute.lexically_normal(), save_as, automatic};
    if (!automatic) confirm_.reset();
    const auto active = saving_.find(buffer.id());
    if (!save_as && active != saving_.end()) {
        const auto* target = &active->second.intent;
        if (active->second.next && !active->second.next->intent.automatic)
            target = &active->second.next->intent;
        intent.destination = target->destination;
        intent.save_as = target->save_as;
    }
    for (const auto& [id, saving] : saving_) {
        if (id == buffer.id()) continue;
        if (same_file(saving.intent.destination, intent.destination) ||
            (saving.next && same_file(saving.next->intent.destination, intent.destination))) {
            set_status("Another tab is saving this file", true);
            return false;
        }
    }
    DocumentSnapshot captured;
    if (snapshot) {
        captured = std::move(*snapshot);
    } else {
        buffer.document().seal_undo_group();
        captured = buffer.document().save_snapshot();
    }
    if (const auto found = saving_.find(buffer.id()); found != saving_.end()) {
        // Ctrl+S во время записи запоминает новый запрос; авто не вытесняет явный.
        QueuedSave queued{std::move(captured), std::move(intent)};
        if (!automatic || !found->second.next || found->second.next->intent.automatic) {
            found->second.next = std::move(queued);
            found->second.auto_after.reset();
        } else {
            found->second.auto_after = std::move(queued);
        }
        buffer.auto_save().wait_for_io();
        return true;
    }
    const bool followup =
        snapshot.has_value() && buffer.path() && same_file(*buffer.path(), intent.destination);
    SavePolicy policy{automatic || followup, buffer.disk_revision(), buffer.disk_digest()};
    auto ticket = file_saver_->submit(captured, intent.destination, policy);
    saving_.emplace(buffer.id(), SavingBuffer{
                                     std::move(captured),
                                     std::move(intent),
                                     std::move(policy),
                                     std::move(ticket),
                                     std::nullopt,
                                     std::nullopt,
                                 });
    save_errors_.erase(buffer.id());
    buffer.auto_save().wait_for_io();
    if (!automatic) set_status(std::format("Saving {}…", buffer.name()), false);
    return true;
}

bool EditorApp::saving_path(const std::filesystem::path& path) const {
    const auto affects = [&](const std::filesystem::path& candidate) {
        return file_ops::relocated(candidate, path, path).has_value();
    };
    return std::ranges::any_of(saving_, [&](const auto& entry) {
        const auto& saving = entry.second;
        const auto* buffer = workspace_.find(entry.first);
        return affects(saving.intent.destination) ||
               (saving.next && affects(saving.next->intent.destination)) ||
               (buffer && buffer->path() && affects(*buffer->path()));
    });
}

bool EditorApp::defer_saves(const std::vector<Buffer*>& buffers, std::string key,
                            std::function<void()> action, bool cancel) {
    std::vector<std::uint64_t> pending;
    for (const auto* buffer : buffers) {
        const auto found = saving_.find(buffer->id());
        if (found == saving_.end()) continue;
        pending.push_back(buffer->id());
        if (cancel) {
            found->second.next.reset();
            found->second.auto_after.reset();
            if (found->second.ticket)
                found->second.ticket->cancel();
            else
                saving_.erase(found);
        }
    }
    if (pending.empty()) return false;
    saving_actions_.insert_or_assign(std::move(key),
                                     SavingAction{std::move(pending), std::move(action)});
    platform_->wake();
    return true;
}

void EditorApp::poll_saves() {
    std::vector<std::uint64_t> ready;
    for (auto& [id, saving] : saving_) {
        if (!saving.ticket)
            saving.ticket =
                file_saver_->submit(saving.snapshot, saving.intent.destination, saving.policy);
        if (saving.ticket && saving.ticket->ready()) ready.push_back(id);
    }
    for (const auto id : ready) {
        const auto found = saving_.find(id);
        if (found == saving_.end()) continue;
        auto saving = std::move(found->second);
        saving_.erase(found);
        const auto result = saving.ticket->result();
        B3ED_DEBUG("save completed: buffer={} state={} published={} error={}", id,
                   saving.snapshot.state, result.published, result.error ? result.error->code : 0);
        if (auto* buffer = workspace_.find(id)) {
            buffer->finish_save(saving.snapshot, saving.intent.destination, result,
                                saving.intent.save_as);
            if (result.error) {
                if (result.error->code != fs::kErrorWriteCancelled ||
                    (saving.next && saving.next->intent.automatic))
                    saving.next.reset();
                saving.auto_after.reset();
                save_errors_[id] = result.error->message;
                if (saving.intent.automatic && result.error->code == fs::kErrorConflict)
                    set_status(std::format("Auto Save paused: {} changed on disk. {} overwrites it",
                                           buffer->name(), key_hint("app.save")),
                               true);
                else if (result.error->code != fs::kErrorWriteCancelled)
                    set_status((saving.intent.automatic ? "Auto Save failed: " : "Save failed: ") +
                                   result.error->message,
                               true);
            } else {
                save_errors_.erase(id);
                if (!saving.intent.automatic)
                    set_status(std::format("Saved {}", buffer->name()), false);
            }
            // Снимок каждого запроса зафиксирован при его получении. После
            // результата предыдущего обновляется только исходная версия диска.
            const auto enqueue = [&](QueuedSave& queued) {
                if (queued.intent.automatic) {
                    if (!buffer->auto_save().enabled() || buffer->auto_save().paused() ||
                        !buffer->is_modified())
                        return;
                    if (composing(*buffer)) {
                        buffer->auto_save().postpone(Clock::now());
                        return;
                    }
                }
                (void)request_save(*buffer, queued.intent.destination, queued.intent.save_as,
                                   queued.intent.automatic, std::move(queued.snapshot));
            };
            if (saving.next) enqueue(*saving.next);
            if (saving.auto_after && saving_.contains(id)) enqueue(*saving.auto_after);
            if (!saving_.contains(id)) check_external_change(*buffer);
        }
        touch_session();
        force_redraw_ = true;
    }
    auto actions = std::exchange(saving_actions_, {});
    for (auto& [key, action] : actions) {
        const bool pending =
            std::ranges::any_of(action.buffers, [&](auto id) { return saving_.contains(id); });
        if (pending)
            saving_actions_.try_emplace(key, std::move(action));
        else
            action.apply();
    }
}
}  // namespace b3ed::app
