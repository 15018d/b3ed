// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Общий путь применения WorkspaceEdit для rename и code actions. Закрытые файлы
// читаются в фоне, все версии/диапазоны проверяются до первой правки. Владелец
// операции задаёт проверку актуальности и получает результат на UI-потоке.

#include "app/editor_app.hpp"
#include "workspace/edit_batch.hpp"

namespace b3ed::app {

EditorApp::EditContext EditorApp::capture_edit_context(LspServer& server,
                                                       std::uint64_t source) const {
    EditContext context;
    context.encoding = server.client->encoding();
    context.source = source;
    context.lifetime = server.lifetime;
    for (const auto& buffer : workspace_.buffers()) {
        EditRevision revision;
        revision.text = buffer->document().version();
        const auto doc = lsp_docs_.find(buffer->id());
        if (doc != lsp_docs_.end() && doc->second.server == &server)
            revision.lsp = doc->second.version;
        context.revisions.emplace(buffer->id(), revision);
    }
    return context;
}

void EditorApp::start_workspace_edit(std::vector<lsp::DocumentEdit> edits, EditContext context,
                                     std::function<bool()> valid, EditCompletion complete) {
    if (workspace_edit_) {
        if (!workspace_edit_->context.lifetime.expired() && workspace_edit_->valid()) {
            complete(Error{0, "Another workspace edit is being applied"}, 0);
            return;
        }
        const auto old = std::move(*workspace_edit_);
        workspace_edit_.reset();
        workspace_edit_loader_->cancel();
        old.complete(Error{0, "Workspace edit cancelled"}, 0);
    }
    if (context.lifetime.expired() || !valid()) {
        complete(Error{0, "Workspace edit is no longer current"}, 0);
        return;
    }
    if (edits.empty()) {
        complete({}, 0);
        return;
    }
    std::vector<std::filesystem::path> paths;
    for (const auto& edit : edits)
        if (!workspace_.find(edit.path)) paths.push_back(edit.path);
    if (!workspace_edit_loader_)
        workspace_edit_loader_ = std::make_unique<FileLoader>([p = platform_] { p->wake(); });
    const auto sequence = workspace_edit_loader_->submit(std::move(paths));
    workspace_edit_ = EditOperation{
        std::move(edits), std::move(context), std::move(valid), std::move(complete), sequence,
    };
}

void EditorApp::workspace_edit_poll() {
    if (!workspace_edit_) return;
    if (workspace_edit_->context.lifetime.expired() || !workspace_edit_->valid()) {
        const auto old = std::move(*workspace_edit_);
        workspace_edit_.reset();
        workspace_edit_loader_->cancel();
        old.complete(Error{0, "Workspace edit cancelled"}, 0);
        return;
    }
    if (!workspace_edit_->loaded) {
        auto ready = workspace_edit_loader_->take();
        if (!ready || ready->sequence != workspace_edit_->sequence) return;
        if (!ready->result) {
            const auto complete = std::move(workspace_edit_->complete);
            workspace_edit_.reset();
            complete(ready->result.error(), 0);
            return;
        }
        workspace_edit_->loaded = std::move(*ready->result);
        for (auto& buffer : *workspace_edit_->loaded)
            buffer->set_file_verifier(workspace_.file_verifier());
    }
    auto& operation = *workspace_edit_;
    const auto fail = [&](const Error& error) {
        const auto complete = std::move(operation.complete);
        workspace_edit_.reset();
        complete(error, 0);
    };
    std::vector<BufferEdit> batch;
    for (const auto& edit : operation.edits) {
        Buffer* buffer = workspace_.find(edit.path);
        if (buffer) {
            const auto revision = operation.context.revisions.find(buffer->id());
            if (revision == operation.context.revisions.end() ||
                revision->second.text != buffer->document().version() ||
                (!revision->second.lsp && buffer->is_modified()) ||
                (edit.version && revision->second.lsp != edit.version)) {
                fail(
                    Error{0, "An edited document changed or is not synchronized with this server"});
                return;
            }
        } else {
            if (edit.version) {
                fail(Error{0, "The server returned a version for a closed document"});
                return;
            }
            for (const auto& loaded : *operation.loaded)
                if (loaded->path() && *loaded->path() == edit.path) buffer = loaded.get();
        }
        if (!buffer) {
            fail(Error{0, "An edited file is no longer available"});
            return;
        }
        auto plan =
            lsp::plan_text_edits(edit.edits, buffer->document().text(), operation.context.encoding);
        if (!plan) {
            fail(plan.error());
            return;
        }
        const auto views = views_of(*buffer);
        SelectionSet selections;
        if (!views.empty()) selections = views.front()->controller().selections();
        batch.push_back(
            {buffer, buffer->document().version(), std::move(*plan), std::move(selections)});
    }
    if (const auto status = apply_edit_batch(batch); !status) {
        if (status.error().code == kDiskVerificationPending) return;
        fail(status.error());
        return;
    }
    auto applied = std::move(operation);
    workspace_edit_.reset();
    for (auto& loaded : *applied.loaded) {
        Buffer& buffer = workspace_.add(std::move(loaded));
        if (buffer.is_modified()) buffer.auto_save().on_edit(Clock::now());
        open_view(buffer);
    }
    for (const auto& edit : batch)
        if (views_of(*edit.buffer).empty()) open_view(*edit.buffer);
    if (const Buffer* source = workspace_.find(applied.context.source))
        activate_existing_view(*source);
    // Новые вкладки не должны уводить фокус из панели ожидающего действия.
    if (quick_->is_open())
        host_->set_focus(&quick_->input());
    else
        host_->set_focus(group_->active());
    applied.complete({}, batch.size());
}

}  // namespace b3ed::app
