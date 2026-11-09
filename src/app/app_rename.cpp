// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Переименование символов: prepareRename → имя → WorkspaceEdit → фоновое чтение
// закрытых файлов → проверка всех документов → правки и вкладки. Панель владеет
// состоянием, запросы и загрузчик держат weak_ptr: Esc отменяет применение.

#include "app/editor_app.hpp"
#include "lsp/workspace_edit.hpp"
#include "workspace/edit_batch.hpp"

namespace b3ed::app {

struct EditorApp::Rename {
    enum class Phase { Preparing, Input, Request, Loading, Failed };
    struct Revision {
        std::uint64_t text = 0;
        std::optional<std::int64_t> lsp;
    };
    Phase phase = Phase::Preparing;
    std::uint64_t buffer = 0;
    std::uint64_t version = 0;
    std::size_t caret = 0;
    std::string uri;
    LspServer* server = nullptr;
    lsp::Encoding encoding = lsp::Encoding::kUtf16;
    std::string original;
    std::string submitted;
    std::map<std::uint64_t, Revision> revisions;
    std::vector<lsp::DocumentEdit> edits;
    std::uint64_t load_sequence = 0;
};

bool EditorApp::rename_current(const Rename& state) const {
    const Buffer* source = workspace_.find(state.buffer);
    const auto doc = lsp_docs_.find(state.buffer);
    return source && source->document().version() == state.version && doc != lsp_docs_.end() &&
           doc->second.uri == state.uri && doc->second.server == state.server;
}

void EditorApp::rename_error(Rename& state, std::string message) {
    state.phase =
        state.phase == Rename::Phase::Preparing ? Rename::Phase::Failed : Rename::Phase::Input;
    quick_->set_empty_text(state.phase == Rename::Phase::Failed ? "Symbol cannot be renamed"
                                                                : "Enter a new name");
    quick_->set_message(std::move(message), true);
    quick_->refresh();
}

void EditorApp::lsp_rename() {
    const auto target = lsp_target();
    if (!target) return;
    lsp::Client& client = *target->server->client;
    if (client.state() != lsp::Client::State::kRunning ||
        !client.has_capability("renameProvider")) {
        set_status("Language server does not support renaming or is not ready", false);
        return;
    }
    if (target->buffer->document().read_only()) {
        set_status("The document is read-only", false);
        return;
    }
    close_popups();
    const auto state = std::make_shared<Rename>();
    state->buffer = target->buffer->id();
    state->version = target->buffer->document().version();
    state->caret = target->view->controller().selections().primary().head;
    state->uri = target->doc->uri;
    state->server = target->server;
    state->encoding = client.encoding();
    const auto text = target->buffer->document().snapshot();
    const auto word = word_at(text, state->caret);
    state->original = text.substr(word.start, word.length());
    const json::Value* provider = client.capabilities().find("renameProvider");
    const json::Value* prepare = provider ? provider->find("prepareProvider") : nullptr;
    const bool preparing = prepare && prepare->as_bool().value_or(false);
    if (!preparing) state->phase = Rename::Phase::Input;
    ui::QuickPanelSpec spec;
    spec.name = "lsp_rename";
    spec.placeholder = "Rename symbol (Enter to apply, Esc to cancel)";
    spec.initial_text = state->original;
    spec.empty_text =
        preparing ? "Checking whether the symbol can be renamed..." : "Enter a new name";
    spec.items = [state](std::string_view query) {
        std::vector<ui::QuickItem> items;
        if (state->phase == Rename::Phase::Input && !query.empty())
            items.push_back({
                .id = "rename",
                .label = std::format("Rename to \"{}\"", query),
            });
        return items;
    };
    spec.on_accept = [this, state](const ui::QuickItem*, std::string_view query) {
        if (state->phase != Rename::Phase::Input) return ui::QuickAccept::kKeepOpen;
        if (query.empty() ||
            std::ranges::all_of(query, [](char c) { return c == ' ' || c == '\t'; })) {
            quick_->set_message("Enter a new name", true);
            return ui::QuickAccept::kKeepOpen;
        }
        if (!rename_current(*state)) {
            rename_error(*state, "Source file changed; run Rename Symbol again");
            return ui::QuickAccept::kKeepOpen;
        }
        if (query == state->original) return ui::QuickAccept::kClose;
        rename_request(state, std::string(query));
        return ui::QuickAccept::kKeepOpen;
    };
    show_quick_panel(std::move(spec));
    quick_->input().controller().set_selections(
        SelectionSet(Selection::range(0, state->original.size())));
    if (!preparing) return;
    json::Object document;
    document.set("uri", state->uri);
    json::Object params;
    params.set("textDocument", std::move(document));
    params.set("position", lsp::to_position(text, state->caret, state->encoding));
    client.request("textDocument/prepareRename", std::move(params),
                   [this, weak = std::weak_ptr(state), text](const json::Value* result,
                                                             const std::string& error) {
                       const auto current = weak.lock();
                       if (!current) return;
                       if (!rename_current(*current)) {
                           rename_error(*current, "Source file changed; run Rename Symbol again");
                           return;
                       }
                       if (!result) {
                           rename_error(*current, error);
                           return;
                       }
                       const auto name = lsp::prepare_rename_name(
                           *result, text, current->caret, current->encoding, current->original);
                       if (!name) {
                           rename_error(*current, name.error().message);
                           return;
                       }
                       if (quick_->query() == current->original) {
                           quick_->set_query(*name);
                           quick_->input().controller().set_selections(
                               SelectionSet(Selection::range(0, name->size())));
                       }
                       current->original = *name;
                       current->phase = Rename::Phase::Input;
                       quick_->set_empty_text("Enter a new name");
                       quick_->set_message("Enter the new name", false);
                       quick_->refresh();
                   });
}

void EditorApp::rename_request(const std::shared_ptr<Rename>& state, std::string name) {
    lsp_flush();
    state->revisions.clear();
    for (const auto& buffer : workspace_.buffers()) {
        Rename::Revision revision;
        revision.text = buffer->document().version();
        const auto doc = lsp_docs_.find(buffer->id());
        if (doc != lsp_docs_.end() && doc->second.server == state->server)
            revision.lsp = doc->second.version;
        state->revisions.emplace(buffer->id(), revision);
    }
    state->submitted = std::move(name);
    state->phase = Rename::Phase::Request;
    quick_->set_empty_text("Renaming symbol...");
    quick_->set_message(std::format("Renaming to \"{}\"...", state->submitted), false);
    quick_->refresh();
    json::Object document;
    document.set("uri", state->uri);
    json::Object params;
    params.set("textDocument", std::move(document));
    const Buffer* source = workspace_.find(state->buffer);
    if (!source) return;
    params.set("position",
               lsp::to_position(source->document().text(), state->caret, state->encoding));
    params.set("newName", state->submitted);
    state->server->client->request(
        "textDocument/rename", std::move(params),
        [this, weak = std::weak_ptr(state)](const json::Value* result, const std::string& error) {
            const auto current = weak.lock();
            if (!current) return;
            if (!rename_current(*current) || quick_->query() != current->submitted) {
                rename_error(*current, "Source file or name changed; run Rename Symbol again");
                return;
            }
            if (!result) {
                rename_error(*current, error);
                return;
            }
            auto edits = lsp::parse_workspace_edit(*result);
            if (!edits) {
                rename_error(*current, edits.error().message);
                return;
            }
            if (edits->empty()) {
                close_overlay();
                set_status("Rename Symbol: no changes", false);
                return;
            }
            current->edits = std::move(*edits);
            std::vector<std::filesystem::path> paths;
            for (const auto& edit : current->edits)
                if (!workspace_.find(edit.path)) paths.push_back(edit.path);
            if (!rename_loader_)
                rename_loader_ = std::make_unique<FileLoader>([p = platform_] { p->wake(); });
            current->phase = Rename::Phase::Loading;
            quick_->set_empty_text("Preparing changes...");
            current->load_sequence = rename_loader_->submit(std::move(paths));
            rename_loading_ = current;
            quick_->set_message("Preparing changes...", false);
        });
}

void EditorApp::rename_poll() {
    if (!rename_loader_) return;
    const auto state = rename_loading_.lock();
    if (!state) {
        rename_loader_->cancel();
        return;
    }
    auto ready = rename_loader_->take();
    if (!ready || ready->sequence != state->load_sequence) return;
    rename_loading_.reset();
    if (!ready->result) {
        rename_error(*state, ready->result.error().message);
        return;
    }
    if (!rename_current(*state) || quick_->query() != state->submitted) {
        rename_error(*state, "Source file or name changed; run Rename Symbol again");
        return;
    }
    std::vector<BufferEdit> batch;
    for (const auto& edit : state->edits) {
        Buffer* buffer = workspace_.find(edit.path);
        if (buffer) {
            const auto revision = state->revisions.find(buffer->id());
            if (revision == state->revisions.end() ||
                revision->second.text != buffer->document().version() ||
                (!revision->second.lsp && buffer->is_modified()) ||
                (edit.version && revision->second.lsp != edit.version)) {
                rename_error(*state, "An edited document changed; run Rename Symbol again");
                return;
            }
        } else {
            if (edit.version) {
                rename_error(*state, "The server returned a version for a closed document");
                return;
            }
            for (const auto& loaded : *ready->result)
                if (loaded->path() && *loaded->path() == edit.path) buffer = loaded.get();
        }
        if (!buffer) {
            rename_error(*state, "An edited file is no longer available");
            return;
        }
        auto plan = lsp::plan_text_edits(edit.edits, buffer->document().text(), state->encoding);
        if (!plan) {
            rename_error(*state, plan.error().message);
            return;
        }
        const auto views = views_of(*buffer);
        SelectionSet selections;
        if (!views.empty()) selections = views.front()->controller().selections();
        batch.push_back(
            {buffer, buffer->document().version(), std::move(*plan), std::move(selections)});
    }
    if (const auto status = apply_edit_batch(batch); !status) {
        rename_error(*state, status.error().message);
        return;
    }
    // Все проверки завершены: открываем затронутые файлы как обычные несохранённые вкладки.
    close_overlay();
    for (auto& loaded : *ready->result) {
        Buffer& buffer = workspace_.add(std::move(loaded));
        if (buffer.is_modified()) buffer.auto_save().on_edit(Clock::now());
        open_view(buffer);
    }
    for (const auto& edit : batch)
        if (views_of(*edit.buffer).empty()) open_view(*edit.buffer);
    if (const Buffer* source = workspace_.find(state->buffer)) activate_existing_view(*source);
    host_->set_focus(group_->active());
    if (group_->active()) group_->active()->controller().reveal_primary();
    set_status(std::format("Renamed in {} files (undo separately in each file)", batch.size()),
               false);
}

}  // namespace b3ed::app
