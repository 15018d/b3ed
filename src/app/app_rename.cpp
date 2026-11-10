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
    Phase phase = Phase::Preparing;
    std::uint64_t buffer = 0;
    std::uint64_t version = 0;
    std::size_t caret = 0;
    std::string uri;
    LspServer* server = nullptr;
    lsp::Encoding encoding = lsp::Encoding::kUtf16;
    std::string original;
    std::string submitted;
    EditContext edit_context;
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
    state->edit_context = capture_edit_context(*state->server, state->buffer);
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
            current->phase = Rename::Phase::Loading;
            quick_->set_empty_text("Preparing changes...");
            quick_->set_message("Preparing changes...", false);
            start_workspace_edit(
                std::move(*edits), current->edit_context,
                [this, weak] {
                    const auto owner = weak.lock();
                    return owner && rename_current(*owner) && quick_->query() == owner->submitted;
                },
                [this, weak](const Status& status, std::size_t count) {
                    const auto owner = weak.lock();
                    if (!owner) return;
                    if (!status) {
                        rename_error(*owner, status.error().message);
                        return;
                    }
                    close_overlay();
                    host_->set_focus(group_->active());
                    if (group_->active()) group_->active()->controller().reveal_primary();
                    set_status(
                        std::format("Renamed in {} files (undo separately in each file)", count),
                        false);
                });
        });
}

}  // namespace b3ed::app
