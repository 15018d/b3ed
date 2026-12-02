// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Языковые серверы в окне: какой сервер у файла (встроенные описания + "lsp_servers"),
// синхронизация документов (didOpen/didChange/didSave/didClose), диагностика —
// подчёркиваниями и в строке состояния, переход к определению, описание символа (hover).
// Протокол и процессы — в src/lsp.

#include "app/editor_app.hpp"

namespace b3ed::app {
namespace {

// Как сервер хочет получать правки: 0 — никак, 1 — весь текст, 2 — изменённые куски.
int sync_kind(const lsp::Client& c) {
    const json::Value* sync = c.capabilities().find("textDocumentSync");
    if (!sync) return 0;
    if (const auto n = sync->as_integer()) return static_cast<int>(*n);
    const json::Value* change = sync->find("change");
    return change && change->as_integer() ? static_cast<int>(*change->as_integer()) : 0;
}

}  // namespace

void EditorApp::lsp_reload_specs() {
    std::vector<std::string> diags;
    lsp_specs_ = language_catalog_
        ? lsp::configured_servers(language_catalog_->registry, settings_->get("lsp_servers"), diags)
        : lsp::configured_servers(settings_->get("lsp_servers"), diags);
    for (const auto& d : diags) report_problem(d);
    lsp_missing_.clear();
}

void EditorApp::lsp_attach(Buffer& b) {
    if (!settings_->get_bool("lsp") || b.scratch() || lsp_docs_.contains(b.id())) return;
    const std::optional<std::filesystem::path>& path = b.path();
    if (!path) return;
    const std::string language = language_id(b);
    const lsp::ServerSpec* spec = lsp::server_for(lsp_specs_, language);
    if (!spec || lsp_missing_.contains(spec->name)) return;
    const std::filesystem::path root = lsp::find_root(
        *spec, *path, project_ ? std::optional(project_->root_path()) : std::nullopt);

    // Сервер (имя + корень): уже запущенный или новый.
    LspServer* server = nullptr;
    for (const auto& s : lsp_servers_)
        if (s->name == spec->name && s->root == root &&
            s->client->state() != lsp::Client::State::kStopped)
            server = s.get();
    if (!server) {
        if (!platform::find_executable(spec->command.front())) {
            lsp_missing_.insert(spec->name);  // не установлен — молча, без сервера
            B3ED_INFO("lsp: {} is not installed ({} not in PATH)", spec->name,
                      spec->command.front());
            return;
        }
        auto command = lsp::prepare_command(*spec, root, fs::state_dir());
        if (!command) {
            report_problem(std::format("{}: {}", spec->name, command.error().message));
            return;
        }
        auto s = std::make_unique<LspServer>();
        s->name = spec->name;
        s->root = root;
        s->storage_lock = std::move(command->storage_lock);
        s->client = std::make_unique<lsp::Client>(
            lsp::Client::Options{.name = spec->name,
                                 .root = root,
                                 .initialization_options = spec->initialization_options,
                                 .wake = [p = platform_] { p->wake(); }},
            lsp::process_transport({.argv = std::move(command->argv), .cwd = root, .env = {}}));
        LspServer* raw = s.get();
        s->client->on_notification = [this, raw](const std::string& method,
                                                 const json::Value& params) {
            lsp_on_notification(*raw, method, params);
        };
        s->client->on_apply_edit = [this, raw](const json::Value& params, lsp::Client::EditReply reply) {
            lsp_apply_edit(*raw, params, std::move(reply));
        };
        s->client->on_error = [this](const std::string& message) { report_problem(message); };
        s->client->on_ready = [this] { lsp_flush(); };
        if (const Status st = s->client->start(); !st) {
            report_problem(std::format("{}: {}", spec->name, st.error().message));
            lsp_missing_.insert(spec->name);
            return;
        }
        B3ED_INFO("lsp: started {} in {}", spec->name, fs::to_utf8(root));
        server = s.get();
        lsp_servers_.push_back(std::move(s));
    }

    LspDoc& doc = lsp_docs_[b.id()];
    doc.server = server;
    doc.uri = lsp::uri_from_path(*path);
    doc.version = 1;
    const std::uint64_t id = b.id();
    doc.changed = b.document().on_change().connect([this, id](const DocumentChange& c) {
        completion_changed(id, c);
        const auto it = lsp_docs_.find(id);
        if (it == lsp_docs_.end()) return;
        LspDoc& d = it->second;
        d.dirty = true;
        const lsp::Client& client = *d.server->client;
        // Одна правка у готового сервера — куском; иначе (мультикурсор, сервер ещё не
        // ответил на initialize) — весь текст.
        if (c.changes.size() != 1 || client.state() != lsp::Client::State::kRunning ||
            sync_kind(client) != 2) {
            d.pending_full = true;
            d.pending.clear();
            return;
        }
        if (d.pending_full) return;
        const TextChange& ch = c.changes.front();
        json::Object change;
        change.set("range", lsp::to_range(c.before, ch.offset, ch.offset + ch.old_length,
                                          client.encoding()));
        change.set("text", c.after.substr(ch.offset, ch.new_length));
        d.pending.emplace_back(std::move(change));
    });
    json::Object item;
    item.set("uri", doc.uri);
    item.set("languageId", lsp::lsp_language_id(*spec, language));
    item.set("version", doc.version);
    item.set("text", b.document().text().text());
    json::Object params;
    params.set("textDocument", std::move(item));
    server->client->notify("textDocument/didOpen", std::move(params));
}

void EditorApp::lsp_detach(std::uint64_t buffer) {
    if (formatting_ && formatting_->source.buffer == buffer) cancel_formatting(false);
    if (completion_ && completion_->buffer == buffer) completion_close();
    if (const Buffer* b = active_buffer(); b && b->id() == buffer) signature_close();
    const auto it = lsp_docs_.find(buffer);
    if (it == lsp_docs_.end()) return;
    it->second.server->client->notify("textDocument/didClose", lsp::document_params(it->second.uri));
    lsp_docs_.erase(it);
    if (const Buffer* b = workspace_.find(buffer))
        for (ui::EditorWidget* v : views_of(*b)) v->controller().set_underlines({});
}

void EditorApp::lsp_reconcile_specs(const std::vector<lsp::ServerSpec>& previous) {
    std::set<std::string> changed;
    for (const auto& before : previous) {
        const auto after = std::ranges::find(lsp_specs_, before.name, &lsp::ServerSpec::name);
        if (after == lsp_specs_.end() || *after != before) changed.insert(before.name);
    }
    if (changed.empty()) return;
    close_popups();
    std::vector<std::uint64_t> detached;
    for (const auto& [id, document] : lsp_docs_)
        if (changed.contains(document.server->name)) detached.push_back(id);
    for (const auto id : detached) lsp_detach(id);
    std::erase_if(lsp_servers_, [&](const auto& server) { return changed.contains(server->name); });
}
void EditorApp::lsp_restart() {
    close_popups();
    std::vector<std::uint64_t> ids;
    ids.reserve(lsp_docs_.size());
    for (const auto& [id, doc] : lsp_docs_) ids.push_back(id);
    for (const std::uint64_t id : ids) lsp_detach(id);
    lsp_servers_.clear();  // остановка серверов (shutdown/exit)
    lsp_reload_specs();
    for (const auto& b : workspace_.buffers())
        if (!views_of(*b).empty()) lsp_attach(*b);
}

void EditorApp::lsp_saved(const Buffer& b) {
    const auto it = lsp_docs_.find(b.id());
    // «Сохранить как»: другой файл (и, может быть, язык) — заново.
    if (it == lsp_docs_.end() || (b.path() && it->second.uri != lsp::uri_from_path(*b.path()))) {
        lsp_detach(b.id());
        if (Buffer* mb = workspace_.find(b.id())) lsp_attach(*mb);
        return;
    }
    lsp_flush_buffer(b.id());
    it->second.server->client->notify("textDocument/didSave", lsp::document_params(it->second.uri));
}

void EditorApp::lsp_poll() {
    // Ответ определения может открыть файл с новым сервером: push_back перемещает
    // vector, поэтому не держим его итераторы во время вызова обработчиков.
    const std::size_t count = lsp_servers_.size();
    for (std::size_t i = 0; i < count; ++i) lsp_servers_[i]->client->poll();
    // Остановившиеся серверы (упали) — их документы откреплены; при следующем открытии файла —
    // запуск заново.
    std::erase_if(lsp_servers_, [&](const std::unique_ptr<LspServer>& s) {
        if (s->client->state() != lsp::Client::State::kStopped) return false;
        return std::ranges::none_of(lsp_docs_,
                                    [&](const auto& kv) { return kv.second.server == s.get(); });
    });
}

void EditorApp::lsp_flush() {
    for (auto& [id, doc] : lsp_docs_)
        if (doc.dirty) lsp_flush_buffer(id);
}

void EditorApp::lsp_flush_buffer(std::uint64_t buffer) {
    const auto it = lsp_docs_.find(buffer);
    const Buffer* b = workspace_.find(buffer);
    if (it == lsp_docs_.end() || !b) return;
    LspDoc& doc = it->second;
    lsp::Client& client = *doc.server->client;
    if (!doc.dirty || client.state() != lsp::Client::State::kRunning) return;
    const int kind = sync_kind(client);
    doc.dirty = false;
    if (kind == 0) return;
    json::Array changes;
    if (doc.pending_full || kind == 1) {
        json::Object full;
        full.set("text", b->document().text().text());
        changes.emplace_back(std::move(full));
    } else {
        changes = std::move(doc.pending);
    }
    doc.pending.clear();
    doc.pending_full = false;
    json::Object id;
    id.set("uri", doc.uri);
    id.set("version", ++doc.version);
    json::Object params;
    params.set("textDocument", std::move(id));
    params.set("contentChanges", std::move(changes));
    client.notify("textDocument/didChange", std::move(params));
}

void EditorApp::lsp_on_notification(LspServer& server, const std::string& method,
                                    const json::Value& params) {
    if (method == "textDocument/publishDiagnostics") {
        const json::Value* uri = params.find("uri");
        const json::Value* list = params.find("diagnostics");
        if (!uri || !uri->as_string() || !list || !list->as_array()) return;
        for (auto& [id, doc] : lsp_docs_) {
            if (doc.uri != *uri->as_string() || doc.server != &server) continue;
            const Buffer* b = workspace_.find(id);
            if (!b) continue;
            if (doc.dirty) continue;  // сервер ещё не видел локальные правки
            const json::Value* published_version = params.find("version");
            if (published_version && !published_version->is_null() &&
                published_version->as_integer() != doc.version)
                continue;
            const TextSnapshot& text = b->document().text();
            doc.diagnostics_text_version = b->document().version();
            doc.diagnostics.clear();
            for (const json::Value& d : *list->as_array()) {
                const json::Value* range = d.find("range");
                const auto r =
                    range ? lsp::from_range(text, *range, server.client->encoding()) : std::nullopt;
                if (!r) continue;
                LspDiagnostic diag;
                diag.raw = d;
                diag.start = r->start;
                diag.end = r->end;
                const json::Value* sev = d.find("severity");
                diag.severity = sev && sev->as_integer()
                                    ? static_cast<std::uint8_t>(
                                          std::clamp<std::int64_t>(*sev->as_integer() - 1, 0, 3))
                                    : 0;
                const json::Value* msg = d.find("message");
                diag.message = msg && msg->as_string() ? *msg->as_string() : std::string();
                if (const json::Value* src = d.find("source");
                    src && src->as_string() && !src->as_string()->empty())
                    diag.message += std::format(" ({})", *src->as_string());
                doc.diagnostics.push_back(std::move(diag));
            }
            std::ranges::sort(doc.diagnostics, {}, &LspDiagnostic::start);
            lsp_apply_diagnostics(*b);
        }
        force_redraw_ = true;
    } else if (method == "window/showMessage") {
        const json::Value* type = params.find("type");
        const json::Value* msg = params.find("message");
        if (msg && msg->as_string())
            set_status(std::format("{}: {}", server.name, *msg->as_string()),
                       type && type->as_integer() == 1);
    }
}

void EditorApp::lsp_apply_diagnostics(const Buffer& b) {
    const auto it = lsp_docs_.find(b.id());
    std::vector<ui::EditorController::Underline> lines;
    if (it != lsp_docs_.end()) {
        const std::vector<LspDiagnostic>& diags = it->second.diagnostics;
        for (std::size_t i = 0; i < diags.size(); ++i)
            lines.push_back(
                {.range = {diags[i].start, diags[i].end}, .kind = diags[i].severity, .tag = i});
    }
    for (ui::EditorWidget* v : views_of(b)) v->controller().set_underlines(lines);
}

// Диагностика под кареткой активной вкладки (диапазоны — из вида: они сдвигаются правками).
const EditorApp::LspDiagnostic* EditorApp::lsp_diagnostic_at_caret() const {
    const ui::EditorWidget* view = group_->active();
    const Buffer* b = buffer_of(view);
    const auto it = b ? lsp_docs_.find(b->id()) : lsp_docs_.end();
    if (it == lsp_docs_.end()) return nullptr;
    const std::size_t caret = view->controller().selections().primary().head;
    const LspDiagnostic* best = nullptr;
    for (const auto& u : view->controller().underlines()) {
        const std::size_t end = std::max(u.range.end, u.range.start + 1);
        if (caret < u.range.start || caret > end || u.tag >= it->second.diagnostics.size())
            continue;
        const LspDiagnostic& d = it->second.diagnostics[u.tag];
        if (!best || d.severity < best->severity) best = &d;  // ошибка важнее предупреждения
    }
    return best;
}

std::string EditorApp::lsp_status_counts() const {
    const Buffer* b = active_buffer();
    const auto it = b ? lsp_docs_.find(b->id()) : lsp_docs_.end();
    if (it == lsp_docs_.end()) return {};
    std::size_t errors = 0;
    std::size_t warnings = 0;
    for (const LspDiagnostic& d : it->second.diagnostics) {
        if (d.severity == 0) ++errors;
        if (d.severity == 1) ++warnings;
    }
    std::string out;
    if (errors) out = std::format("{} error{}", errors, errors == 1 ? "" : "s");
    if (warnings)
        out += std::format("{}{} warning{}", out.empty() ? "" : ", ", warnings,
                           warnings == 1 ? "" : "s");
    return out;
}

std::optional<EditorApp::LspTarget> EditorApp::lsp_target() {
    ui::EditorWidget* view = group_->active();
    Buffer* b = buffer_of(view);
    const auto it = b ? lsp_docs_.find(b->id()) : lsp_docs_.end();
    if (it == lsp_docs_.end()) {
        if (!b) {
            set_status("No file", false);
        } else if (b->scratch()) {
            set_status("Language servers are unavailable in this view", false);
        } else if (!settings_->get_bool("lsp")) {
            set_status("Language servers are Off. Enable in Settings > Languages", false);
        } else if (!b->path()) {
            set_status("Save this file before using language servers", false);
        } else if (const auto* spec = lsp::server_for(lsp_specs_, language_id(*b))) {
            if (lsp_missing_.contains(spec->name) && !platform::find_executable(spec->command.front()))
                set_status(std::format("{} is missing. Install it or check PATH, then restart language servers",
                                       spec->command.front()), false);
            else
                set_status(std::format("{} is unavailable. Restart language servers or check its command", spec->name), false);
        } else {
            set_status(std::format("No language server configured for {}. Check user settings", language_id(*b)), false);
        }
        return std::nullopt;
    }
    if (it->second.server->client->state() == lsp::Client::State::kStopped) {
        set_status(std::format("{} stopped. Open Language Server Log for details", it->second.server->name), true);
        return std::nullopt;
    }
    lsp_flush_buffer(b->id());  // сервер должен видеть текущий текст
    return LspTarget{it->second.server, &it->second, b, view};
}

bool EditorApp::lsp_source_current(const LspSource& source) const {
    const auto* buffer = workspace_.find(source.buffer);
    const auto doc = lsp_docs_.find(source.buffer);
    return buffer && buffer->document().version() == source.version && doc != lsp_docs_.end() &&
           doc->second.uri == source.uri && doc->second.server == source.server;
}

void EditorApp::lsp_hover() {
    const auto t = lsp_target();
    if (!t) return;
    lsp::Client& client = *t->server->client;
    const std::size_t caret = t->view->controller().selections().primary().head;
    auto params = lsp::position_params(t->doc->uri, t->buffer->document().text(), caret,
                                      client.encoding());
    const std::uint64_t id = t->buffer->id();
    client.request(
        "textDocument/hover", std::move(params),
        [this, id, caret](const json::Value* r, const std::string& e) {
            ui::EditorWidget* view = group_->active();
            const Buffer* b = buffer_of(view);
            // Пока ждали — ушли на другую вкладку или сдвинули каретку: не показывать устаревшее.
            if (!b || b->id() != id || view->controller().selections().primary().head != caret)
                return;
            const json::Value* contents = r ? r->find("contents") : nullptr;
            const std::string text = contents ? lsp::plain_text(*contents) : std::string();
            if (text.empty()) {
                set_status(r ? std::string("No information") : std::format("Hover: {}", e), !r);
                return;
            }
            if (!hover_) hover_ = std::make_unique<ui::InfoPopup>(measurer_);
            hover_->set_text(text);
            hover_->place(view->caret_rect(), host_->root().bounds());
            hover_open_ = true;
            host_->add_popup(*hover_);
        });
}

void EditorApp::close_hover() {
    if (!hover_open_) return;
    hover_open_ = false;
    if (hover_) host_->remove_popup(*hover_);
}

void EditorApp::lsp_goto_diagnostic(int direction) {
    ui::EditorWidget* view = group_->active();
    const Buffer* b = buffer_of(view);
    const auto it = b ? lsp_docs_.find(b->id()) : lsp_docs_.end();
    const auto& lines =
        view ? view->controller().underlines() : std::vector<ui::EditorController::Underline>{};
    if (it == lsp_docs_.end() || lines.empty()) {
        set_status("No problems", false);
        return;
    }
    std::vector<ui::EditorController::Underline> sorted = lines;
    std::ranges::sort(sorted, {}, [](const auto& u) { return u.range.start; });
    const std::size_t caret = view->controller().selections().primary().head;
    const ui::EditorController::Underline* target = nullptr;
    if (direction > 0) {
        for (const auto& u : sorted)
            if (u.range.start > caret) {
                target = &u;
                break;
            }
        if (!target) target = &sorted.front();
    } else {
        for (const auto& u : sorted)
            if (u.range.start < caret) target = &u;
        if (!target) target = &sorted.back();
    }
    view->controller().set_selections(SelectionSet(Selection::caret(target->range.start)));
    view->controller().reveal_primary();
    if (target->tag < it->second.diagnostics.size())
        set_status(it->second.diagnostics[target->tag].message, false);
}

// Журнал серверов (их stderr) — справочной вкладкой.
void EditorApp::lsp_show_log() {
    std::string text;
    for (const auto& s : lsp_servers_) {
        const auto state = s->client->state();
        const auto label = state == lsp::Client::State::kStarting ? "starting"
                         : state == lsp::Client::State::kRunning ? "running" : "stopped";
        text +=
            std::format("==== {} ({}) — {}\n", s->name, fs::to_utf8(s->root), label);
        text += s->client->log_text();
        if (!text.ends_with('\n')) text.push_back('\n');
    }
    if (!lsp_missing_.empty()) {
        text += "\nNot installed (not in PATH):";
        for (const std::string& name : lsp_missing_) text += " " + name;
        text.push_back('\n');
    }
    if (text.empty()) text = "No language servers are running.\n";
    for (const auto& other : workspace_.buffers()) {
        if (!other->path() && other->name() == "Language Servers") {  // уже открыт — обновить
            Document& doc = other->document();
            doc.set_read_only(false);
            (void)doc.replace(0, doc.text().size(), text);
            doc.set_read_only(true);
            activate_existing_view(*other);
            return;
        }
    }
    Buffer& log = workspace_.new_untitled(text);
    log.set_display_name("Language Servers");
    log.set_scratch(true);
    log.document().set_read_only(true);
    open_view(log);
}

void EditorApp::register_lsp_commands() {
    add_command("lsp.goto_definition", [this] { lsp_find_locations(false); });
    add_command("lsp.find_references", [this] { lsp_find_locations(true); });
    add_command("lsp.format_document", [this] { lsp_format(false); });
    add_command("lsp.format_selection", [this] { lsp_format(true); });
    add_command("lsp.cancel_formatting", [this] { cancel_formatting(true); });
    add_command("lsp.code_actions", [this] { lsp_code_actions(); });
    add_command("lsp.organize_imports", [this] { lsp_code_actions("source.organizeImports"); });
    add_command("lsp.rename", [this] { lsp_rename(); });
    add_command("lsp.hover", [this] { lsp_hover(); });
    add_command("lsp.next_diagnostic", [this] { lsp_goto_diagnostic(1); });
    add_command("lsp.previous_diagnostic", [this] { lsp_goto_diagnostic(-1); });
    add_command("lsp.restart", [this] {
        lsp_restart();
        set_status("Language servers restarted", false);
    });
    add_command("lsp.show_log", [this] { lsp_show_log(); });
}

}  // namespace b3ed::app
