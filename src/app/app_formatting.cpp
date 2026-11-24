// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Форматирование не захватывает фокус: пользователь может двигать курсор или отменить
// ожидание. Правка текста, смена документа/сервера и новый запрос отменяют старый ответ.
// Отступы берутся у вида, а результат проверяется и применяется одним шагом undo.

#include "app/editor_app.hpp"
#include "lsp/workspace_edit.hpp"
#include "workspace/edit_batch.hpp"

namespace b3ed::app {

void EditorApp::cancel_formatting(bool report) {
    if (!formatting_) return;
    formatting_.reset();
    if (report) set_status("Formatting cancelled", false);
}

void EditorApp::formatting_poll() {
    if (!formatting_) return;
    const auto* view = group_->active();
    const Buffer* buffer = buffer_of(view);
    if (!view || !buffer || buffer->id() != formatting_->source.buffer ||
        !lsp_source_current(formatting_->source) ||
        (formatting_->selection_only &&
         view->controller().selections() != formatting_->selections))
        cancel_formatting(true);
}

void EditorApp::lsp_format(bool selection_only) {
    const auto target = lsp_target();
    if (!target) return;
    const auto& controller = target->view->controller();
    if (target->buffer->document().read_only()) {
        set_status("The document is read-only", false);
        return;
    }
    const SelectionSet selections = controller.selections();
    if (selection_only && (selections.size() != 1 || selections.primary().empty())) {
        set_status("Select a single range to format", false);
        return;
    }
    lsp::Client& client = *target->server->client;
    const std::string_view capability =
        selection_only ? "documentRangeFormattingProvider" : "documentFormattingProvider";
    if (client.state() != lsp::Client::State::kRunning || !client.has_capability(capability)) {
        set_status(selection_only
                       ? "Language server does not support selection formatting or is not ready"
                       : "Language server does not support document formatting or is not ready",
                   false);
        return;
    }
    close_popups();
    const auto state = std::make_shared<FormatRequest>();
    state->source = target->source();
    state->selection_only = selection_only;
    state->selections = selections;
    formatting_ = state;
    const auto text = target->buffer->document().snapshot();
    const lsp::Encoding encoding = client.encoding();
    auto params = lsp::document_params(target->doc->uri);
    json::Object options;
    options.set("tabSize", controller.options().indent.width);
    options.set("insertSpaces", !controller.options().indent.use_tabs);
    params.set("options", std::move(options));
    if (selection_only)
        params.set("range", lsp::to_range(text, selections.primary().start(),
                                          selections.primary().end(), encoding));
    set_status(selection_only ? "Formatting selection..." : "Formatting document...", false);
    client.request(selection_only ? "textDocument/rangeFormatting" : "textDocument/formatting",
                   std::move(params),
                   [this, weak = std::weak_ptr(state), text, encoding](const json::Value* result,
                                                                       const std::string& error) {
                       const auto current = weak.lock();
                       if (!current || formatting_ != current) return;
                       formatting_poll();
                       if (formatting_ != current) return;
                       formatting_.reset();  // применение своей правки больше не считается отменой
                       if (!result) {
                           set_status(std::format("Format: {}", error), true);
                           return;
                       }
                       auto plan = lsp::plan_formatting(*result, text, encoding);
                       if (!plan) {
                           set_status(std::format("Format: {}", plan.error().message), true);
                           return;
                       }
                       if (plan->empty()) {
                           set_status("No formatting changes", false);
                           return;
                       }
                       Buffer* buffer = workspace_.find(current->source.buffer);
                       ui::EditorWidget* view = group_->active();
                       if (!buffer || !view) return;
                       BufferEdit edit{
                           buffer,
                           current->source.version,
                           std::move(*plan),
                           view->controller().selections(),
                       };
                       if (const auto status = apply_edit_batch(std::span(&edit, 1)); !status) {
                           set_status(std::format("Format: {}", status.error().message), true);
                           return;
                       }
                       if (host_->focus() == view) view->controller().reveal_primary();
                       set_status(current->selection_only ? "Selection formatted (one undo step)"
                                                          : "Document formatted (one undo step)",
                                  false);
                   });
}

}  // namespace b3ed::app
