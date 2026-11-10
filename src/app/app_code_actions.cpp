// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Code actions: запрос для каретки/выделения, панель выбора, ленивый resolve,
// общий WorkspaceEdit и команды только исходному языковому серверу. Запросы
// держат weak_ptr панели: Esc/замена панели запрещают дальнейшее применение.

#include "app/editor_app.hpp"
#include "lsp/code_actions.hpp"

namespace b3ed::app {

struct EditorApp::CodeActions {
    enum class Phase { Request, Ready, Resolve, Applying, Executing, Done, Failed };
    Phase phase = Phase::Request;
    std::uint64_t buffer = 0;
    std::uint64_t version = 0;
    std::string uri;
    LspServer* server = nullptr;
    std::weak_ptr<bool> lifetime;
    json::Value capabilities;
    EditContext context;
    std::string requested_kind;
    std::vector<lsp::CodeAction> actions;
    std::optional<lsp::CodeAction> chosen;
    bool had_edits = false;
    bool command_done = false;
    std::size_t pending_replies = 0;
    std::string command_error;
};

bool EditorApp::code_actions_current(const CodeActions& state) const {
    if (state.lifetime.expired()) return false;
    const Buffer* source = workspace_.find(state.buffer);
    const auto doc = lsp_docs_.find(state.buffer);
    return source && source->document().version() == state.version && doc != lsp_docs_.end() &&
           doc->second.uri == state.uri && doc->second.server == state.server &&
           state.server->client->state() == lsp::Client::State::kRunning;
}

void EditorApp::code_actions_fail(CodeActions& state, std::string message) {
    state.phase = state.had_edits || state.actions.empty() ? CodeActions::Phase::Failed
                                                           : CodeActions::Phase::Ready;
    if (state.had_edits) message += " (text changes remain; undo separately in each file)";
    quick_->set_empty_text("No code actions available");
    quick_->set_message(std::move(message), true);
    quick_->refresh();
}

void EditorApp::lsp_code_actions(std::string_view kind) {
    const auto target = lsp_target();
    if (!target) return;
    lsp::Client& client = *target->server->client;
    if (client.state() != lsp::Client::State::kRunning ||
        !client.has_capability("codeActionProvider")) {
        set_status("Language server does not support code actions or is not ready", false);
        return;
    }
    if (target->buffer->document().read_only()) {
        set_status("The document is read-only", false);
        return;
    }
    const auto& selections = target->view->controller().selections();
    if (selections.size() != 1) {
        set_status("Use a single caret or selection for code actions", false);
        return;
    }
    close_popups();
    lsp_flush();  // в контексте — версии всех открытых документов, видимые серверу
    const auto state = std::make_shared<CodeActions>();
    state->buffer = target->buffer->id();
    state->version = target->buffer->document().version();
    state->uri = target->doc->uri;
    state->server = target->server;
    state->lifetime = target->server->lifetime;
    state->capabilities = client.capabilities();
    state->context = capture_edit_context(*target->server, state->buffer);
    state->requested_kind = kind;
    code_actions_ = state;
    const Selection selection = selections.primary();
    json::Object document;
    document.set("uri", state->uri);
    json::Object params;
    params.set("textDocument", std::move(document));
    params.set("range", lsp::to_range(target->buffer->document().text(), selection.start(),
                                      selection.end(), client.encoding()));
    json::Array diagnostics;
    if (target->doc->diagnostics_text_version == state->version)
        for (const auto& diagnostic : target->doc->diagnostics)
            if (diagnostic.start <= selection.end() && diagnostic.end >= selection.start())
                diagnostics.push_back(diagnostic.raw);
    json::Object context;
    context.set("diagnostics", std::move(diagnostics));
    context.set("triggerKind", 1);
    if (!kind.empty()) context.set("only", json::Array{json::Value(std::string(kind))});
    params.set("context", std::move(context));
    show_code_actions_panel(state);
    client.request(
        "textDocument/codeAction", std::move(params),
        [this, weak = std::weak_ptr(state)](const json::Value* result, const std::string& error) {
            const auto current = weak.lock();
            if (!current) return;
            if (!code_actions_current(*current)) {
                code_actions_fail(*current, "Source file changed; run Code Actions again");
                return;
            }
            if (!result) {
                code_actions_fail(*current, error);
                return;
            }
            current->actions = lsp::parse_code_actions(*result, current->requested_kind);
            current->phase = CodeActions::Phase::Ready;
            quick_->set_empty_text("No matching code actions");
            quick_->refresh();
        });
}

void EditorApp::show_code_actions_panel(const std::shared_ptr<CodeActions>& state) {
    ui::QuickPanelSpec spec;
    spec.name = "lsp_code_actions";
    spec.placeholder =
        state->requested_kind.empty() ? "Code actions (filter by title)" : "Organize imports";
    spec.empty_text = "Finding code actions...";
    spec.items = [state](std::string_view query) {
        std::vector<ui::QuickItem> items;
        if (state->phase != CodeActions::Phase::Ready) return items;
        for (std::size_t i = 0; i < state->actions.size(); ++i) {
            const auto& action = state->actions[i];
            std::string disabled = action.disabled;
            if (action.command && !lsp::command_supported(*action.command, state->capabilities))
                disabled = "Command is not supported by this language server";
            std::string hint = "unavailable";
            if (disabled.empty()) hint = action.preferred ? "preferred" : "";
            items.push_back({
                .id = std::to_string(i),
                .label = action.title,
                .detail = disabled.empty() ? action.kind : disabled,
                .hint = std::move(hint),
                .disabled = !disabled.empty(),
            });
        }
        ui::fuzzy_filter(items, query);
        return items;
    };
    spec.on_accept = [this, state](const ui::QuickItem* item, std::string_view) {
        if (!item || state->phase != CodeActions::Phase::Ready) return ui::QuickAccept::kKeepOpen;
        if (!code_actions_current(*state)) {
            code_actions_fail(*state, "Source file changed; run Code Actions again");
            return ui::QuickAccept::kKeepOpen;
        }
        std::size_t index = 0;
        const auto [end, error] =
            std::from_chars(item->id.data(), item->id.data() + item->id.size(), index);
        if (error != std::errc() || end != item->id.data() + item->id.size() ||
            index >= state->actions.size())
            return ui::QuickAccept::kKeepOpen;
        code_action_select(state, index);
        return ui::QuickAccept::kKeepOpen;
    };
    show_quick_panel(std::move(spec));
}

void EditorApp::code_action_select(const std::shared_ptr<CodeActions>& state, std::size_t index) {
    state->chosen = state->actions[index];
    const auto& action = *state->chosen;
    if (!action.disabled.empty()) {
        quick_->set_message(action.disabled, true);
        return;
    }
    if (action.command && !lsp::command_supported(*action.command, state->capabilities)) {
        quick_->set_message("Command is not supported by this language server", true);
        return;
    }
    const auto* provider = state->capabilities.find("codeActionProvider");
    const auto* resolve = provider ? provider->find("resolveProvider") : nullptr;
    const bool needs_resolve =
        action.literal && !action.edit && (action.raw.find("data") || !action.command);
    if (needs_resolve && resolve && resolve->as_bool().value_or(false)) {
        state->phase = CodeActions::Phase::Resolve;
        quick_->set_empty_text("Preparing code action...");
        quick_->refresh();
        state->server->client->request(
            "codeAction/resolve", action.raw,
            [this, weak = std::weak_ptr(state)](const json::Value* result,
                                                const std::string& message) {
                const auto current = weak.lock();
                if (!current) return;
                if (!code_actions_current(*current)) {
                    code_actions_fail(*current, "Source file changed; run Code Actions again");
                    return;
                }
                if (!result) {
                    code_actions_fail(*current, message);
                    return;
                }
                auto actions =
                    lsp::parse_code_actions(json::Array{*result}, current->requested_kind);
                if (actions.size() != 1) {
                    code_actions_fail(*current, "Invalid resolved code action");
                    return;
                }
                current->chosen = std::move(actions.front());
                code_action_apply(current);
            });
    } else {
        code_action_apply(state);
    }
}

void EditorApp::code_action_apply(const std::shared_ptr<CodeActions>& state) {
    if (!state->chosen) return;
    const auto& action = *state->chosen;
    if (!action.disabled.empty()) {
        code_actions_fail(*state, action.disabled);
        return;
    }
    if (action.command && !lsp::command_supported(*action.command, state->capabilities)) {
        code_actions_fail(*state, "Command is not supported by this language server");
        return;
    }
    if (!action.edit) {
        if (!action.command) {
            code_actions_fail(*state, "Code action has no edit or supported command");
            return;
        }
        code_action_command(state);
        return;
    }
    auto edits = lsp::parse_workspace_edit(*action.edit);
    if (!edits) {
        code_actions_fail(*state, edits.error().message);
        return;
    }
    state->phase = CodeActions::Phase::Applying;
    quick_->set_empty_text("Applying code action...");
    quick_->refresh();
    start_workspace_edit(
        std::move(*edits), state->context,
        [this, weak = std::weak_ptr(state)] {
            const auto current = weak.lock();
            return current && current->phase == CodeActions::Phase::Applying &&
                   code_actions_current(*current);
        },
        [this, weak = std::weak_ptr(state)](const Status& status, std::size_t count) {
            const auto current = weak.lock();
            if (!current) return;
            if (!status) {
                code_actions_fail(*current, status.error().message);
                return;
            }
            current->had_edits = count != 0;
            code_action_refresh_context(*current);
            code_action_command(current);
        });
}

void EditorApp::code_action_refresh_context(CodeActions& state) {
    if (const Buffer* source = workspace_.find(state.buffer))
        state.version = source->document().version();
    lsp_flush();
    state.context = capture_edit_context(*state.server, state.buffer);
}

void EditorApp::code_action_command(const std::shared_ptr<CodeActions>& state) {
    if (!state->chosen || !state->chosen->command) {
        state->phase = CodeActions::Phase::Done;
        return;
    }
    if (!code_actions_current(*state)) {
        code_actions_fail(*state, "Source file changed; run Code Actions again");
        return;
    }
    // Только JSON-RPC исходному серверу: это не команда приложения и не shell.
    const auto& command = *state->chosen->command;
    json::Object params;
    params.set("command", command.name);
    params.set("arguments", command.arguments);
    state->phase = CodeActions::Phase::Executing;
    executing_code_action_ = state;
    quick_->set_empty_text("Running code action...");
    quick_->refresh();
    state->server->client->request(
        "workspace/executeCommand", std::move(params),
        [weak = std::weak_ptr(state)](const json::Value* result, const std::string& error) {
            const auto current = weak.lock();
            if (!current || current->phase != CodeActions::Phase::Executing) return;
            current->command_done = true;
            if (!result && current->command_error.empty()) current->command_error = error;
        });
}

void EditorApp::lsp_apply_edit(LspServer& server, const json::Value& params,
                               lsp::Client::EditReply reply) {
    const auto reject = [&](std::string reason) {
        json::Object response;
        response.set("applied", false);
        response.set("failureReason", std::move(reason));
        reply(std::move(response));
    };
    const auto state = executing_code_action_.lock();
    if (!state || state->phase != CodeActions::Phase::Executing || state->server != &server ||
        !code_actions_current(*state)) {
        reject("No selected code action is awaiting workspace edits");
        return;
    }
    const auto* edit = params.find("edit");
    if (!edit || !edit->is_object()) {
        state->command_error = "Missing or invalid workspace edit";
        reject(state->command_error);
        return;
    }
    auto edits = lsp::parse_workspace_edit(*edit);
    if (!edits) {
        reject(edits.error().message);
        state->command_error = edits.error().message;
        return;
    }
    ++state->pending_replies;
    start_workspace_edit(
        std::move(*edits), state->context,
        [this, weak = std::weak_ptr(state)] {
            const auto current = weak.lock();
            return current && current->phase == CodeActions::Phase::Executing &&
                   current->command_error.empty() && code_actions_current(*current);
        },
        [this, weak = std::weak_ptr(state), reply = std::move(reply)](const Status& status,
                                                                      std::size_t count) {
            const auto current = weak.lock();
            json::Object response;
            response.set("applied", static_cast<bool>(status));
            if (!status) response.set("failureReason", status.error().message);
            if (current) {
                --current->pending_replies;
                if (status) {
                    current->had_edits = current->had_edits || count != 0;
                    code_action_refresh_context(*current);
                } else if (current->command_error.empty()) {
                    current->command_error = status.error().message;
                }
            }
            reply(std::move(response));
        });
}

void EditorApp::code_actions_poll() {
    const auto state = code_actions_.lock();
    if (!state || state->phase == CodeActions::Phase::Failed) return;
    if (!code_actions_current(*state)) {
        state->phase = CodeActions::Phase::Failed;
        quick_->set_empty_text("Source changed; run Code Actions again");
        quick_->refresh();
        return;
    }
    if (state->phase == CodeActions::Phase::Executing && state->command_done &&
        state->pending_replies == 0) {
        if (!state->command_error.empty()) {
            code_actions_fail(*state, state->command_error);
            return;
        }
        state->phase = CodeActions::Phase::Done;
    }
    if (state->phase == CodeActions::Phase::Done) {
        close_overlay();
        set_status(state->had_edits ? "Code action applied (undo separately in each file)"
                                    : "Code action completed",
                   false);
    }
}

}  // namespace b3ed::app
