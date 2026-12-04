// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Автодополнение и подсказка параметров от языкового сервера.
//
// Дополнение: запрос — при наборе символа слова (или символа-триггера сервера: ".", "->",
// "::") и по Ctrl+Space; дальше набор фильтрует полученный список на месте (сервер
// спрашивается заново, только если отдал не всё — isIncomplete). Принятие — одна правка
// (вместе с additionalTextEdits, например #include), сниппет включает общий режим
// заполнения полей. Подсказка параметров — над кареткой, после "(" и ",", обновляется при наборе.

#include "app/editor_app.hpp"

namespace b3ed::app {
namespace {

// Начало слова, которое заканчивается в pos.
std::size_t word_start(const TextSnapshot& text, std::size_t pos) {
    const std::size_t line_start = text.line_start(text.line_of_offset(pos));
    while (pos > line_start && completion::is_word_byte(text.at(pos - 1))) --pos;
    return pos;
}

#if B3ED_WITH_TOOLS
// Символы-триггеры сервера (completionProvider / signatureHelpProvider).
std::vector<std::string> triggers(const lsp::Client& c, std::string_view provider,
                                  std::string_view field) {
    std::vector<std::string> out;
    const json::Value* p = c.capabilities().find(provider);
    const json::Value* list = p ? p->find(field) : nullptr;
    if (const json::Array* a = list ? list->as_array() : nullptr)
        for (const json::Value& v : *a)
            if (const std::string* s = v.as_string(); s && !s->empty()) out.push_back(*s);
    return out;
}

// Текст перед кареткой кончается триггером — какой (самый длинный).
std::string matched_trigger(const TextSnapshot& text, std::size_t caret,
                            const std::vector<std::string>& list) {
    std::string best;
    for (const std::string& t : list) {
        if (t.size() > caret || t.size() <= best.size()) continue;
        if (text.substr(caret - t.size(), t.size()) == t) best = t;
    }
    return best;
}

#endif
}  // namespace

bool EditorApp::completion_visible() const {
    return completion_popup_ && host_->has_popup(*completion_popup_);
}
bool EditorApp::signature_visible() const {
    return signature_popup_ && host_->has_popup(*signature_popup_);
}

void EditorApp::completion_close() {
#if B3ED_WITH_TOOLS
    completion_request_.cancel();
#endif
    completion_.reset();
    ++completion_generation_;
    if (completion_visible()) host_->remove_popup(*completion_popup_);
}

void EditorApp::signature_close() {
#if B3ED_WITH_TOOLS
    signature_request_.cancel();
#endif
    signature_open_ = false;
    ++signature_generation_;
    if (signature_visible()) host_->remove_popup(*signature_popup_);
}

void EditorApp::close_popups() {
#if B3ED_WITH_TOOLS
    close_hover();
#endif
    completion_close();
    signature_close();
}

void EditorApp::completion_request(bool explicit_invoke, std::string_view trigger) {
    if (host_->focus() != group_->active()) return;
    if (auto* editor = active_editor(); editor && editor->snippet_active()) {
        if (!explicit_invoke) return;
        editor->execute(ui::EditorCommand::SnippetCancel);
    }
#if B3ED_WITH_TOOLS
    const auto t = lsp_target();  // и отправить серверу текущий текст
    if (!t || !t->server->client->has_capability("completionProvider")) {
        request_plugin_completions(explicit_invoke, trigger);
        return;
    }
    if (t->buffer->document().read_only() || t->view->controller().selections().size() != 1 ||
        !t->view->controller().selections().primary().empty())
        return;  // мультикурсор — без дополнения
    lsp::Client& client = *t->server->client;
    const TextSnapshot text = t->buffer->document().snapshot();
    const std::size_t caret = t->view->controller().selections().primary().head;
    auto params = lsp::position_params(t->doc->uri, text, caret, client.encoding());
    json::Object context;
    const bool incomplete = completion_ && completion_->list.incomplete;
    int trigger_kind = trigger.empty() ? 1 : 2;  // Invoked / TriggerCharacter
    if (incomplete) trigger_kind = 3;            // TriggerForIncompleteCompletions
    context.set("triggerKind", trigger_kind);
    if (!trigger.empty()) context.set("triggerCharacter", std::string(trigger));
    params.set("context", std::move(context));

    Completion c;
    c.buffer = t->buffer->id();
    c.view = t->view;
    c.word_start = word_start(text, caret);
    c.caret = caret;
    const std::uint64_t generation = ++completion_generation_;
    completion_ = std::move(c);
    if (completion_visible()) host_->remove_popup(*completion_popup_);
    const lsp::Encoding enc = client.encoding();
    completion_request_.cancel();
    completion_request_.client = &client;
    completion_request_.lifetime = t->server->lifetime;
    completion_request_.id = client.request("textDocument/completion", std::move(params),
                   [this, generation, text, enc](const json::Value* r, const std::string&) {
                       if (generation != completion_generation_ || !completion_)
                           return;  // устарел или закрыли
                       completion_request_.id = 0;
                       if (!r) {
                           completion_close();
                           return;
                       }
                       completion_->list = lsp::parse_completion(*r, text, enc);
                       // Пока ждали неполный ответ, префикс уже изменился: серверу нужен
                       // ещё один запрос, иначе недостающие варианты так и не появятся.
                       if (completion_->list.incomplete && !completion_->pending_changes.empty()) {
                           completion_request(false, {});
                           return;
                       }
                       completion::rebase_completion(completion_->list, completion_->pending_changes);
                       completion_->pending_changes.clear();
                       completion_->waiting = false;
                       completion_show();
                   });
#else
    request_plugin_completions(explicit_invoke, trigger);
#endif
}

void EditorApp::completion_show() {
    if (!completion_) return;
    Completion& c = *completion_;
    const Buffer* b = workspace_.find(c.buffer);
    if (!b || group_->active() != c.view || host_->focus() != c.view ||
        c.view->controller().selections().primary().head < c.word_start) {
        completion_close();
        return;
    }
    const TextSnapshot& text = b->document().text();
    const std::size_t caret = c.view->controller().selections().primary().head;
    c.prefix = text.substr(c.word_start, caret - c.word_start);
    c.ranked = completion::rank_completion(c.list.items, c.prefix);
    // Единственный вариант совпал с набранным полностью — показывать нечего.
    if (c.ranked.empty() ||
        (c.ranked.size() == 1 && c.list.items[c.ranked.front().index].insert == c.prefix)) {
        const bool keep = c.list.incomplete && !c.list.items.empty();
        if (!keep) completion_close();
        if (completion_visible()) host_->remove_popup(*completion_popup_);
        return;
    }
    std::vector<ui::CompletionRow> rows;
    rows.reserve(c.ranked.size());
    for (const completion::RankedItem& r : c.ranked) {
        const completion::CompletionItem& it = c.list.items[r.index];
        rows.push_back({.kind = it.kind, .label = it.label, .detail = it.detail, .match = r.match});
    }
    if (!completion_popup_) {
        completion_popup_ = std::make_unique<ui::CompletionPopup>(measurer_);
        completion_popup_->on_click = [this](std::size_t row) { pending_completion_click_ = row; };
    }
    completion_popup_->set_rows(std::move(rows));
    // Якорь — начало слова в строке каретки (каретка минус ширина набранного).
    const render::Rect caret_rect = c.view->caret_rect();
    const render::Rect anchor{
        caret_rect.x - measurer_.layout(c.prefix).width,
        caret_rect.y,
        1,
        caret_rect.h,
    };
    completion_popup_->place(anchor, host_->root().bounds());
    host_->add_popup(*completion_popup_);
}

void EditorApp::completion_accept(std::size_t row) {
    if (!completion_ || row >= completion_->ranked.size()) return;
    const Completion c = *completion_;  // копия: закрытие ниже сбросит состояние
    completion_close();
    Buffer* b = workspace_.find(c.buffer);
    if (!b || group_->active() != c.view) return;
    if (c.from_plugin && (host_->focus() != c.view || b->document().version() != c.version ||
        c.view->controller().selections().size() != 1 || !c.view->controller().selections().primary().empty() ||
        c.view->controller().selections().primary().head != c.caret)) return;
    const completion::CompletionItem& item = c.list.items[c.ranked[row].index];
    ui::EditorController& ctl = c.view->controller();
    const std::size_t caret = ctl.selections().primary().head;
    const std::size_t start = std::min(item.edit_start.value_or(c.word_start), caret);
    const std::size_t end = item.edit_end.value_or(caret);
    if (end < start || end > b->document().text().size()) return;

    std::optional<ExpandedSnippet> expanded;
    if (item.snippet_source) {
        auto result = ctl.prepare_snippet(*item.snippet_source, ctl.selections().primary());
        if (!result) { set_status(result.error().message, true); return; }
        expanded = std::move(*result);
    }
    const auto& inserted = expanded ? expanded->text : item.insert;

    // Правки по возрастанию, без пересечений с основной (иначе — только основная).
    std::vector<completion::CompletionItem::Edit> extra;
    for (const auto& e : item.additional)
        if (e.end <= start || e.start >= end) extra.push_back(e);
    std::ranges::sort(extra, {}, &completion::CompletionItem::Edit::start);
    std::vector<TextEdit> edits;
    std::size_t shift = 0;  // сдвиг начала основной правки вставками перед ней
    bool main_added = false;
    for (const auto& e : extra) {
        if (!main_added && e.start >= end) {
            edits.push_back({start, end - start, inserted});
            main_added = true;
        }
        edits.push_back({e.start, e.end - e.start, e.text});
        if (e.end <= start) shift += e.text.size() - (e.end - e.start);
    }
    if (!main_added) edits.push_back({start, end - start, inserted});
    const std::size_t new_start = start + shift;
    const Selection after = expanded ? snippet_initial_selection(*expanded, new_start)
        : Selection::caret(new_start + inserted.size());
    if (const Status st = b->document().apply(edits,
                                              EditOptions{
                                                  .selections_before = ctl.selections(),
                                                  .selections_after = SelectionSet(after),
                                              });
        !st) {
        set_status(st.error().message, true);
        return;
    }
    ctl.set_selections(SelectionSet(after));
    if (expanded) {
        std::vector<PlacedSnippet> placements;
        placements.push_back({std::move(*expanded), new_start});
        ctl.begin_snippet(std::move(placements));
    }
    ctl.reveal_primary();
#if B3ED_WITH_TOOLS
    // Вставили вызов — подсказка параметров.
    if (item.insert.find('(') != std::string::npos && settings_->get_bool("signature_help"))
        signature_request();
#endif

}

void EditorApp::completion_changed(std::uint64_t buffer, const DocumentChange& change) {
    if (!completion_ || completion_->buffer != buffer) return;
    if (completion_->from_plugin) { completion_close(); return; }
    for (const TextChange& edit : change.changes) {
        // Только локальный набор/удаление в текущем слове: undo, автоформатирование и
        // правки другого вида не должны применять ответ к уже другому контексту.
        if (change.cause != ChangeCause::Edit || edit.offset < completion_->word_start ||
            edit.offset > completion_->caret ||
            edit.old_length > completion_->caret - edit.offset) {
            completion_close();
            return;
        }
        completion_->caret = map_offset(completion_->caret, edit, Bias::After);
    }
    if (completion_->waiting) {
        completion_->pending_changes.insert(completion_->pending_changes.end(),
                                            change.changes.begin(), change.changes.end());
    } else {
        completion::rebase_completion(completion_->list, change.changes);
    }
}

void EditorApp::completion_after_events() {
    if (const auto row = std::exchange(pending_completion_click_, std::nullopt))
        completion_accept(*row);
    const std::string typed = std::exchange(typed_, {});
    // Открытое дополнение — следить за кареткой: вне слова — закрыть, иначе — фильтровать.
    if (completion_) {
        const Buffer* b = workspace_.find(completion_->buffer);
        ui::EditorWidget* view = completion_->view;
        const bool same_place = b && group_->active() == view && host_->focus() == view &&
                                view->controller().selections().size() == 1 &&
                                view->controller().selections().primary().empty();
        const std::size_t caret = same_place ? view->controller().selections().primary().head : 0;
        if (!same_place || caret != completion_->caret || caret < completion_->word_start ||
            (!completion_->from_plugin && word_start(b->document().text(), caret) != completion_->word_start)) {
            completion_close();
        } else if (!completion_->waiting &&
                   b->document().text().substr(completion_->word_start,
                                               caret - completion_->word_start) !=
                       completion_->prefix) {
            if (completion_->list.incomplete) {
                completion_request(false, {});  // сервер отдал не всё — спросить заново
            } else {
                completion_show();
            }
        }
    }
    // Правка внутри вызова — активный параметр мог смениться (сервер ответит null — закроем).
    if (signature_open_) {
        const Buffer* ab = active_buffer();
        if (!ab || ab->id() != signature_buffer_ || host_->focus() != group_->active()) {
            signature_close();
        } else if (ab->document().version() != signature_version_ ||
                   group_->active()->controller().selections().primary().head != signature_caret_) {
            signature_request();
        }
    }
    if (typed.empty() || typed.size() > 4) return;  // вставка из буфера — не повод
    const Buffer* b = active_buffer();
#if B3ED_WITH_TOOLS
    const auto doc = b ? lsp_docs_.find(b->id()) : lsp_docs_.end();
    ui::EditorWidget* view = group_->active();
    if (!b || !view || host_->focus() != view) return;
    if (doc == lsp_docs_.end() || doc->second.server->client->state() != lsp::Client::State::kRunning ||
        !doc->second.server->client->has_capability("completionProvider")) {
        if (settings_->get_bool("auto_complete")) request_plugin_completions(false, typed);
        if (doc == lsp_docs_.end() || doc->second.server->client->state() != lsp::Client::State::kRunning) return;
    }
    const lsp::Client& client = *doc->second.server->client;
    const TextSnapshot& text = b->document().text();
    const std::size_t caret = view->controller().selections().primary().head;
    if (settings_->get_bool("signature_help") && !signature_open_) {
        const std::string sig = matched_trigger(
            text, caret, triggers(client, "signatureHelpProvider", "triggerCharacters"));
        if (!sig.empty()) signature_request();
    }
    if (!settings_->get_bool("auto_complete") || !client.has_capability("completionProvider")) return;
    const std::string trigger =
        matched_trigger(text, caret, triggers(client, "completionProvider", "triggerCharacters"));
    if (!trigger.empty()) {
        completion_close();
        completion_request(false, trigger);
    } else if (!completion_ && completion::is_word_byte(typed.back())) {
        completion_request(false, {});
    }
#else
    if (b && group_->active() && host_->focus() == group_->active() && settings_->get_bool("auto_complete"))
        request_plugin_completions(false, typed);
#endif

}

void EditorApp::signature_request() {
#if B3ED_WITH_TOOLS
    const Buffer* b = active_buffer();
    const auto it = b ? lsp_docs_.find(b->id()) : lsp_docs_.end();
    if (it == lsp_docs_.end() ||
        !it->second.server->client->has_capability("signatureHelpProvider"))
        return;
    const auto t = lsp_target();
    if (!t) return;
    lsp::Client& client = *t->server->client;
    const std::size_t caret = t->view->controller().selections().primary().head;
    auto params = lsp::position_params(t->doc->uri, t->buffer->document().text(), caret,
                                      client.encoding());
    const std::uint64_t generation = ++signature_generation_;
    signature_open_ = true;
    signature_version_ = t->buffer->document().version();
    signature_caret_ = caret;
    signature_buffer_ = t->buffer->id();
    ui::EditorWidget* view = t->view;
    const std::uint64_t version = signature_version_;
    const std::uint64_t buffer = t->buffer->id();
    signature_request_.cancel();
    signature_request_.client = &client;
    signature_request_.lifetime = t->server->lifetime;
    signature_request_.id = client.request(
        "textDocument/signatureHelp", std::move(params),
        [this, generation, view, version, buffer, caret](const json::Value* r, const std::string&) {
            if (generation != signature_generation_ || group_->active() != view ||
                host_->focus() != view)
                return;
            signature_request_.id = 0;
            const Buffer* current = workspace_.find(buffer);
            if (!current || current->document().version() != version ||
                view->controller().selections().primary().head != caret)
                return;
            const lsp::SignatureHelp help =
                r ? lsp::parse_signature_help(*r) : lsp::SignatureHelp{};
            if (help.text.empty()) {
                signature_close();
                return;
            }
            if (!signature_popup_) signature_popup_ = std::make_unique<ui::InfoPopup>(measurer_);
            signature_popup_->set_text(help.text);
            if (help.parameter)
                signature_popup_->set_highlight(help.parameter->first, help.parameter->second);
            signature_popup_->place(view->caret_rect(), host_->root().bounds(), true);
            host_->add_popup(*signature_popup_);
        });
#endif

}

void EditorApp::register_completion_commands() {
    add_command("completion.trigger", [this] {
        completion_close();
        completion_request(true, {});
    });
    add_command("completion.next", [this] {
        if (completion_popup_) completion_popup_->move_selection(1);
    });
    add_command("completion.previous", [this] {
        if (completion_popup_) completion_popup_->move_selection(-1);
    });
    add_command("completion.page_down", [this] {
        if (completion_popup_) completion_popup_->move_page(1);
    });
    add_command("completion.page_up", [this] {
        if (completion_popup_) completion_popup_->move_page(-1);
    });
    add_command("completion.accept", [this] {
        if (completion_popup_ && completion_visible())
            completion_accept(completion_popup_->selected());
    });
    add_command("completion.close", [this] { completion_close(); });
#if B3ED_WITH_TOOLS
    add_command("signature.show", [this] { signature_request(); });
    add_command("signature.close", [this] { signature_close(); });
#endif

}

}  // namespace b3ed::app
