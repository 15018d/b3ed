// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Ссылки и определения: быстрая панель открывается сразу, ответ не блокирует ввод.
// Её колбэки владеют списком адресов; запрос хранит weak_ptr. После Esc или открытия
// другой панели поздний ответ теряет владельца и уже не может перехватить фокус.

#include <charconv>

#include "app/editor_app.hpp"
#include "lsp/locations.hpp"

namespace b3ed::app {
namespace {

struct Locations {
    std::vector<lsp::Location> targets;
    std::uint64_t buffer = 0;
    std::uint64_t version = 0;
    NavigationPoint origin;
};

}  // namespace

void EditorApp::lsp_open_location(const lsp::Location& location, lsp::Encoding encoding,
                                  bool select, NavigationPoint origin) {
    NavigationRequest request;
    request.target.path = location.path;
    request.origin = std::move(origin);
    request.location = location;
    request.encoding = encoding;
    request.select = select;
    start_navigation(std::move(request));
}

void EditorApp::lsp_find_locations(bool references) {
    const auto target = lsp_target();
    if (!target) return;
    lsp::Client& client = *target->server->client;
    if (client.state() != lsp::Client::State::kRunning) {
        set_status("Language server is not ready", false);
        return;
    }
    const std::string_view provider = references ? "referencesProvider" : "definitionProvider";
    if (!client.has_capability(provider)) {
        set_status(references ? "Language server does not support references"
                              : "Language server does not support definitions",
                   false);
        return;
    }
    cancel_navigation();
    close_popups();
    const lsp::Encoding encoding = client.encoding();
    json::Object document;
    document.set("uri", target->doc->uri);
    json::Object params;
    params.set("textDocument", std::move(document));
    params.set("position",
               lsp::to_position(target->buffer->document().text(),
                                target->view->controller().selections().primary().head, encoding));
    if (references) {
        json::Object context;
        context.set("includeDeclaration", true);
        params.set("context", std::move(context));
    }
    const auto state = std::make_shared<Locations>();
    state->buffer = target->buffer->id();
    state->version = target->buffer->document().version();
    const auto origin = navigation_point();
    if (!origin) return;
    state->origin = *origin;
    ui::QuickPanelSpec spec;
    spec.name = references ? "lsp_references" : "lsp_definitions";
    spec.placeholder = references ? "References (filter by file or position)"
                                  : "Definitions (filter by file or position)";
    spec.empty_text = references ? "Finding references..." : "Finding definitions...";
    spec.items = [this, state](std::string_view query) {
        std::vector<ui::QuickItem> items;
        items.reserve(state->targets.size());
        for (std::size_t i = 0; i < state->targets.size(); ++i) {
            const lsp::Location& location = state->targets[i];
            items.push_back({
                .id = std::to_string(i),
                .label = std::format("{}:{}:{}", display_path(location.path), location.line + 1,
                                     location.character + 1),
            });
        }
        ui::fuzzy_filter(items, query);
        return items;
    };
    spec.on_accept = [this, state, encoding, references](const ui::QuickItem* item,
                                                         std::string_view) {
        if (!item) return ui::QuickAccept::kKeepOpen;
        const Buffer* source = workspace_.find(state->buffer);
        if (!source || source->document().version() != state->version) {
            quick_->set_message("Source file changed; run the command again", true);
            return ui::QuickAccept::kKeepOpen;
        }
        std::size_t index = 0;
        const auto [end, error] =
            std::from_chars(item->id.data(), item->id.data() + item->id.size(), index);
        if (error != std::errc() || end != item->id.data() + item->id.size() ||
            index >= state->targets.size())
            return ui::QuickAccept::kKeepOpen;
        defer(
            [this, location = state->targets[index], encoding, references, origin = state->origin] {
                lsp_open_location(location, encoding, references, origin);
            });
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
    client.request(
        references ? "textDocument/references" : "textDocument/definition", std::move(params),
        [this, weak = std::weak_ptr(state), encoding, references](const json::Value* result,
                                                                  const std::string& error) {
            const auto current = weak.lock();
            if (!current) return;
            const Buffer* source = workspace_.find(current->buffer);
            if (!source || source->document().version() != current->version) {
                quick_->set_empty_text("Source file changed; run the command again");
                return;
            }
            if (!result) {
                quick_->set_empty_text("Language server request failed");
                quick_->set_message(error, true);
                return;
            }
            current->targets = lsp::parse_locations(*result);
            if (!references && current->targets.size() == 1) {
                const lsp::Location location = current->targets.front();
                close_overlay();
                lsp_open_location(location, encoding, false, current->origin);
                return;
            }
            quick_->set_empty_text(references ? "No references found" : "No definitions found");
            quick_->refresh();
            if (!current->targets.empty())
                quick_->set_message(
                    std::format("{} {}", current->targets.size(),
                                references ? "references (including declaration)" : "definitions"),
                    false);
        });
}

}  // namespace b3ed::app
