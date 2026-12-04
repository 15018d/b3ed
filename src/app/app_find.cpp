// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/editor_app.hpp"

namespace b3ed::app {

std::optional<ui::FindPanel::Field> EditorApp::find_field() const {
    const auto& p = layout_->find_panel();
    return p.visible() ? p.field_of(host_->focus()) : std::nullopt;
}

// Редактор, в котором ищем: активная вкладка (не поле панели).
ui::EditorController* EditorApp::find_target() const {
    ui::EditorWidget* w = group_->active();
    return w ? &w->controller() : nullptr;
}

void EditorApp::show_find(ui::FindMode mode) {
    find_.cancel();
    find_.error.reset();
    ui::FindPanel& panel = layout_->find_panel();
    sync_find_scope(true);
    if (ui::project_find(mode)) panel.set_in_selection(false);
    if (const ui::EditorController* c = find_target()) {
        // Выделение (одна строка) — в поле поиска, как в Sublime/VS Code.
        const Selection& s = c->selections().primary();
        if (!panel.visible() && !panel.in_selection() && !s.empty() && s.length() < 500) {
            const std::string sel = c->document().text().substr(s.start(), s.length());
            if (sel.find('\n') == std::string::npos)
                panel.set_text(ui::FindPanel::Field::kFind, sel);
        }
        find_.anchor = s.start();
    }
#if B3ED_WITH_TOOLS
    if (ui::project_find(mode) && panel.text(ui::FindPanel::Field::kWhere).empty() &&
        !project_)
        panel.set_status("No folder open: searching open files", false);
#endif
    panel.show(mode);
    layout_->set_find_panel_visible(true);
    ui::EditorWidget& field = panel.field(ui::FindPanel::Field::kFind);
    field.controller().set_selections(
        SelectionSet(Selection{0, field.controller().document().text().size()}));
    host_->set_focus(&field);
    find_.key = {};
    update_find(false);
}

void EditorApp::close_find() {
    remember_find();
    find_.cancel();
    find_.error.reset();
    if (find_.highlighted) find_.highlighted->set_highlights({});
    find_.highlighted = nullptr;
    const bool had_focus = find_field().has_value();
    layout_->set_find_panel_visible(false);
    if (had_focus || !host_->focus()) host_->set_focus(group_->active());
}

// Подсветить совпадения в активной вкладке; move_selection — поиск по мере набора
// (выделить первое совпадение от места, где начали искать).
void EditorApp::update_find(bool move_selection) {
    ui::FindPanel& panel = layout_->find_panel();
    ui::EditorController* target = find_target();
    sync_find_scope();
    if (find_.highlighted && find_.highlighted != target)
        find_.highlighted->set_highlights({});
    find_.highlighted = target;
    if (!panel.visible() || ui::project_find(panel.mode()) || !target) {
        find_.cancel();
        if (target) target->set_highlights({});
#if B3ED_WITH_TOOLS
        if (ui::project_find(panel.mode())) {
            panel.set_status(
                project_ ? std::format("in {}", project_->root().name) : "in open files", false);
        }
#endif
        return;
    }
    const auto query = panel.query();
    const auto* buffer = active_buffer();
    const FindSession::Key key{target, buffer ? buffer->id() : 0, target->document().version(), query, current_find_scope()};
    if (find_.pending && find_.pending->replacement &&
        (find_.pending->source != target->selections() ||
         *find_.pending->replacement != panel.text(ui::FindPanel::Field::kReplace))) {
        find_.cancel();
    }
    if (find_.pending && find_.pending->key == key && !move_selection) return;
    if (query.pattern.empty()) {
        find_.cancel();
        find_.error.reset();
        find_.matches.clear();
        target->set_highlights({});
        panel.set_status("", false);
        return;
    }
    if (key != find_.key || move_selection) {
        find_.actions.clear();
        start_document_search(DocumentSearch::Mode::kHighlights, move_selection);
    }
    update_find_status();
}

void EditorApp::start_document_search(DocumentSearch::Mode mode, bool move_selection) {
    auto* target = find_target();
    const auto* buffer = active_buffer();
    if (!target || !buffer) return;
    sync_find_scope();
    const auto query = layout_->find_panel().query();
    const auto source = target->selections();
    const FindSession::Key key{target, buffer->id(), target->document().version(), query, current_find_scope()};
    const auto from =
        mode == DocumentSearch::Mode::kNext ? source.primary().end() : source.primary().start();
    DocumentSearch::Request request{
        .query = query,
        .text = target->document().snapshot(),
        .mode = mode,
        .from = from,
        .limit = kMaxFindMatches,
        .scope = key.scope,
    };
    std::optional<std::string> replacement;
    if (mode == DocumentSearch::Mode::kReplaceNext || mode == DocumentSearch::Mode::kReplaceAll) {
        replacement = layout_->find_panel().text(ui::FindPanel::Field::kReplace);
        request.replacement = *replacement;
        request.selection = {source.primary().start(), source.primary().end()};
    }
    const auto generation = find_.worker.start(std::move(request));
    find_.pending =
        FindSession::Pending{key, source, mode, generation, move_selection, std::move(replacement)};
    find_.key = key;
    find_.error.reset();
    if (mode == DocumentSearch::Mode::kHighlights || mode == DocumentSearch::Mode::kSelections) {
        find_.matches.clear();
        target->set_highlights({});
    }
    if (layout_->find_panel().visible()) update_find_status();
}

void EditorApp::poll_find() {
    auto reply = find_.worker.take();
    if (!reply || !find_.pending || reply->generation != find_.pending->generation) return;
    const auto pending = *find_.pending;
    find_.pending.reset();
    auto* target = find_target();
    const auto* buffer = active_buffer();
    if (!target || !buffer || pending.key.editor != target || pending.key.buffer != buffer->id() ||
        pending.key.version != target->document().version() ||
        pending.key.query != layout_->find_panel().query() || pending.key.scope != current_find_scope()) {
        find_.key = {};
        find_.actions.clear();
        return;
    }
    if (pending.replacement &&
        (target->selections() != pending.source ||
         *pending.replacement != layout_->find_panel().text(ui::FindPanel::Field::kReplace))) {
        find_.actions.clear();
        find_.key = {};
        return;
    }
    if (reply->error) {
        find_.error = reply->error->message;
        find_.actions.clear();
        if (layout_->find_panel().visible())
            update_find_status();
        else
            set_status(*find_.error, true);
        return;
    }
    if (pending.replacement) {
        apply_find_replacements(pending, *reply);
        return;
    }
    const bool same_selection = target->selections() == pending.source;
    if (pending.mode == DocumentSearch::Mode::kHighlights ||
        pending.mode == DocumentSearch::Mode::kSelections) {
        find_.matches = std::move(reply->matches);
        find_.truncated = reply->truncated;
        target->set_highlights(find_.matches);
        if (pending.mode == DocumentSearch::Mode::kSelections) {
            if (same_selection && !find_.matches.empty()) {
                std::vector<Selection> selections;
                selections.reserve(find_.matches.size());
                for (const auto& match : find_.matches)
                    selections.push_back({match.start, match.end});
                target->set_selections(SelectionSet(std::move(selections)));
                const auto count = find_.matches.size();
                close_find();
                set_status(std::format("{} selections", count), false);
            } else {
                update_find_status();
            }
            return;
        }
        if (pending.move_selection && same_selection && !find_.matches.empty()) {
            const auto it =
                std::ranges::lower_bound(find_.matches, find_.anchor, {}, &TextRange::start);
            const auto match = it != find_.matches.end() ? *it : find_.matches.front();
            target->set_selections(SelectionSet(Selection{match.start, match.end}));
            target->reveal_primary();
        }
        update_find_status();
        if (same_selection)
            (void)continue_find_actions();
        else
            find_.actions.clear();
        return;
    }
    if (same_selection && reply->selected) {
        const auto match = *reply->selected;
        const bool wrapped = pending.mode == DocumentSearch::Mode::kNext
                                 ? match.start < pending.source.primary().start()
                                 : match.start > pending.source.primary().start();
        target->set_selections(SelectionSet(Selection{match.start, match.end}));
        target->reveal_primary();
        find_.anchor = match.start;
        update_find_status(wrapped ? "  (wrapped)" : "");
    } else if (!same_selection) {
        find_.actions.clear();
    } else {
        set_status(std::format("\"{}\" not found", layout_->find_panel().query().pattern), true);
    }
    if (!continue_find_actions()) {
        find_.key = {};
        if (layout_->find_panel().visible()) update_find(false);
    }
}

void EditorApp::update_find_status(std::string_view suffix) {
    ui::FindPanel& panel = layout_->find_panel();
    const ui::EditorController* target = find_target();
    if (panel.in_selection() && !find_.scope.has_text()) { panel.set_status("No selected range", false); return; }
    if (find_.pending) { panel.set_status("Searching...", false); return; }
    if (find_.error) { panel.set_status(*find_.error, true); return; }
    if (find_.matches.empty()) {
        panel.set_status(panel.query().pattern.empty() ? "" : "No results",
                         !panel.query().pattern.empty());
        return;
    }
    const std::string total =
        std::format("{}{}", find_.matches.size(), find_.truncated ? "+" : "");
    std::string text = std::format("{} matches", total);
    if (target) {
        const Selection& s = target->selections().primary();
        const auto it = std::ranges::find(find_.matches, TextRange{s.start(), s.end()});
        if (it != find_.matches.end())
            text = std::format("{} of {}", (it - find_.matches.begin()) + 1, total);
    }
    panel.set_status(text + (panel.in_selection() ? "  (selection)" : "") + std::string(suffix), false);
}

bool EditorApp::continue_find_actions() {
    if (find_.actions.empty()) return false;
    auto action = std::move(find_.actions.front());
    find_.actions.pop_front();
    if (action.replacement &&
        *action.replacement != layout_->find_panel().text(ui::FindPanel::Field::kReplace)) {
        find_.actions.clear();
        return false;
    }
    start_document_search(action.mode);
    return true;
}

void EditorApp::request_find_action(DocumentSearch::Mode mode) {
    sync_find_scope(); remember_find(true);
    const auto* target = find_target();
    if (!target) return;
    if (layout_->find_panel().query().pattern.empty()) {
        if (!layout_->find_panel().visible()) show_find(ui::FindMode::kFind);
        return;
    }
    const bool replace =
        mode == DocumentSearch::Mode::kReplaceNext || mode == DocumentSearch::Mode::kReplaceAll;
    if (replace && layout_->find_panel().visible() && ui::project_find(layout_->find_panel().mode())) {
        set_status("Use Enter to preview project replacements", false);
        return;
    }
    if (replace && target->document().read_only()) {
        set_status("The document is read-only", true);
        return;
    }
    const auto* buffer = active_buffer();
    const FindSession::Key key{
        .editor = target,
        .buffer = buffer ? buffer->id() : 0,
        .version = target->document().version(),
        .query = layout_->find_panel().query(),
        .scope = current_find_scope(),
    };
    std::optional<std::string> replacement;
    if (replace) replacement = layout_->find_panel().text(ui::FindPanel::Field::kReplace);
    if (replacement && std::ranges::any_of(find_.actions, [&](const auto& action) {
            return action.replacement && action.replacement != replacement;
        }))
        find_.actions.clear();
    if (find_.pending && find_.pending->key == key &&
        (!find_.pending->replacement || *find_.pending->replacement == layout_->find_panel().text(ui::FindPanel::Field::kReplace)) &&
        (find_.pending->mode == DocumentSearch::Mode::kNext ||
         find_.pending->mode == DocumentSearch::Mode::kPrevious ||
         find_.pending->mode == DocumentSearch::Mode::kReplaceNext ||
         (find_.pending->mode == DocumentSearch::Mode::kHighlights &&
          find_.pending->move_selection)) &&
        find_.pending->source == target->selections() &&
        mode != DocumentSearch::Mode::kReplaceAll) {
        find_.actions.push_back({mode, std::move(replacement)});
        return;
    }
    find_.actions.clear();
    start_document_search(mode);
}

// Alt+Enter: совпадения превращаются в мультикурсоры после проверки исходной версии.
void EditorApp::find_all() {
    sync_find_scope(); remember_find(true);
    find_.actions.clear();
    start_document_search(DocumentSearch::Mode::kSelections);
}

void EditorApp::apply_find_replacements(const FindSession::Pending& pending,
                                        const DocumentSearch::Reply& reply) {
    auto* target = find_target();
    if (!target) return;
    auto selections = target->selections();
    const bool single = pending.mode == DocumentSearch::Mode::kReplaceNext;
    if (!reply.edits.empty()) {
        const auto status =
            single ? apply_selected_replacement(*target->document_ptr(), selections,
                                                reply.edits.front())
                   : apply_replacements(*target->document_ptr(), selections, reply.edits);
        if (!status) {
            find_.error = status.error().message;
            find_.actions.clear();
            update_find_status();
            return;
        }
        target->set_selections(std::move(selections));
    }
    if (single) {
        start_document_search(DocumentSearch::Mode::kNext);
    } else {
        set_status(std::format("Replaced {} occurrences (one undo step)", reply.edits.size()),
                   false);
        find_.actions.clear();
        find_.key = {};
        update_find(false);
    }
}

void EditorApp::register_find_commands() {
    add_command("find.show_in_selection", [this] { show_find_selection(); });
    add_command("find.toggle_selection", [this] { toggle_find_selection(); });
    add_command("find.history_previous", [this] { step_find_history(-1); });
    add_command("find.history_next", [this] { step_find_history(1); });
    add_command("find.clear_history", [this] { clear_find_history(); });
    add_command("find.show", [this] { show_find(ui::FindMode::kFind); });
    add_command("find.show_replace", [this] { show_find(ui::FindMode::kReplace); });
#if B3ED_WITH_TOOLS
    add_command("find.show_replace_in_files", [this] { show_find(ui::FindMode::kReplaceInFiles); });
    add_command("find.toggle_replacement", [this] { toggle_preview_item(); });
    add_command("find.apply_replacements", [this] { apply_preview(); });
    add_command("find.show_in_files", [this] { show_find(ui::FindMode::kFindInFiles); });
#endif
    add_command("find.next", [this] { request_find_action(DocumentSearch::Mode::kNext); });
    add_command("find.previous", [this] { request_find_action(DocumentSearch::Mode::kPrevious); });
    add_command("find.all", [this] { find_all(); });
    add_command("find.replace_next", [this] { request_find_action(DocumentSearch::Mode::kReplaceNext); });
    add_command("find.replace_all", [this] { request_find_action(DocumentSearch::Mode::kReplaceAll); });
#if B3ED_WITH_TOOLS
    add_command("find.run_in_files", [this] { run_find_in_files(); });
#endif
    add_command("find.toggle_regex", [this] { layout_->find_panel().toggle_regex(); });
    add_command("find.toggle_case", [this] { layout_->find_panel().toggle_case(); });
    add_command("find.toggle_whole_word", [this] { layout_->find_panel().toggle_whole_word(); });
    add_command("find.next_field", [this] { step_find_field(1); });
    add_command("find.previous_field", [this] { step_find_field(-1); });
    add_command("find.close", [this] { close_find(); });
#if B3ED_WITH_TOOLS
    add_command("find.goto_result", [this] { goto_result(); });
    add_command("find.next_result", [this] { step_result(1); });
    add_command("find.previous_result", [this] { step_result(-1); });
#endif
}

void EditorApp::step_find_field(int direction) {
    ui::FindPanel& panel = layout_->find_panel();
    const auto f = find_field();
    if (!f) return;
    ui::EditorWidget& next = panel.field(panel.neighbour_field(*f, direction));
    next.controller().set_selections(
        SelectionSet(Selection{0, next.controller().document().text().size()}));
    host_->set_focus(&next);
}

#if B3ED_WITH_TOOLS
Buffer& EditorApp::results_buffer() {
    if (Buffer* b = workspace_.find(results_buffer_id_)) return *b;
    Buffer& b = workspace_.new_untitled();
    b.set_display_name("Find Results");
    b.set_scratch(true);
    b.document().set_read_only(true);
    results_buffer_id_ = b.id();
    return b;
}

// Изменить текст вкладки результатов (она только для чтения).
void EditorApp::write_results(Document& doc, std::size_t offset, std::size_t erase,
                              std::string_view text) {
    doc.set_read_only(false);
    (void)doc.replace(offset, erase, text);
    doc.set_read_only(true);
}

void EditorApp::set_results_highlights() {
    if (const Buffer* b = workspace_.find(results_buffer_id_))
        for (ui::EditorWidget* v : views_of(*b))
            v->controller().set_highlights(results_highlights_);
}

void EditorApp::run_find_in_files() {
    remember_find(true);
    ui::FindPanel& panel = layout_->find_panel();
    const FindQuery query = panel.query();
    if (query.pattern.empty()) return;
    if (replace_preview_ && replace_preview_->applying) {
        panel.set_status("Wait for the current replacements to finish", true);
        return;
    }
    const bool preview = panel.mode() == ui::FindMode::kReplaceInFiles;
    const auto replacement = panel.text(ui::FindPanel::Field::kReplace);
    if (preview && (query.regex || query.pattern.find_first_of("\r\n") != std::string::npos ||
                    replacement.find_first_of("\r\n") != std::string::npos || replacement.size() > 512)) {
        panel.set_status("Use single-line literals and a replacement of at most 512 bytes", true);
        return;
    }
    auto finder = Finder::create(query);
    if (!finder) {
        panel.set_status(finder.error().message, true);
        return;
    }
    const std::string where = panel.text(ui::FindPanel::Field::kWhere);
    const std::filesystem::path root = project_ ? project_->root_path() : std::filesystem::path();
    std::map<std::filesystem::path, TextSnapshot> open;
    if (preview) replace_preview_.emplace().replacement = replacement;
    else replace_preview_.reset();
    for (const auto& b : workspace_.buffers()) {
        if (!b->path()) continue;
        open.emplace(*b->path(), b->document().snapshot());
        if (preview) replace_preview_->open_versions.emplace(*b->path(), std::pair{b->id(), b->document().version()});
    }

    Buffer& rb = results_buffer();
    rb.set_display_name(preview ? "Replace Preview" : "Find Results");
    if (!activate_existing_view(rb)) open_view(rb);
    std::string flags;
    if (query.regex) flags += ", regex";
    if (query.case_sensitive) flags += ", case sensitive";
    if (query.whole_word) flags += ", whole word";
    std::string scope = where;
    if (scope.empty()) scope = project_ ? project_->root().name : std::string("open files");
    write_results(rb.document(), 0, rb.document().text().size(),
                  std::format("Searching for \"{}\" in {}{}\n", query.pattern, scope, flags));
    if (preview) write_results(rb.document(), rb.document().text().size(), 0,
        "Space: include/exclude file or match. Ctrl+Enter: apply selected replacements.\n");
    result_lines_.clear();
    results_highlights_.clear();
    result_cursor_.reset();
    set_results_highlights();
    search_done_reported_ = false;
    search_->start(std::move(*finder),
                   parse_where(where, root, file_filter_from_settings(*settings_)),
                   std::move(open), preview);
    close_find();
    if (const auto views = views_of(rb); !views.empty()) host_->set_focus(views.front());
    set_status("Searching...", false);
}

std::string EditorApp::display_path(const std::filesystem::path& p) const {
    if (project_) {
        const auto rel = p.lexically_relative(project_->root_path());
        if (!rel.empty() && *rel.begin() != "..") return fs::to_generic_utf8(rel);
    }
    return fs::to_utf8(p);
}

// Новые результаты — в конец вкладки (по мере нахождения).
void EditorApp::drain_project_search() {
    if (search_done_reported_) return;
    ProjectSearch::Stats stats;
    auto batch = search_->take(&stats);
    Buffer* rb = workspace_.find(results_buffer_id_);
    if (!rb) {  // вкладку закрыли — поиск больше не нужен
        search_->cancel();
        search_done_reported_ = true;
        return;
    }
    Document& doc = rb->document();
    std::string text;
    std::size_t line = doc.text().line_count() - 1;  // текст всегда кончается '\n'
    std::size_t offset = doc.text().size();
    const auto add = [&](std::string_view s) {
        text += s;
        offset += s.size();
        line += static_cast<std::size_t>(std::ranges::count(s, '\n'));
    };
    for (const FileHits& fh : batch) {
        add("\n");
        PreviewFile* file = nullptr;
        if (replace_preview_) {
            file = &replace_preview_->files[line];
            file->path = fh.path;
            file->digest = fh.disk_digest;
            add("[x] ");
        }
        add(display_path(fh.path) + ":\n");
        for (const LineHit& h : fh.hits) {
            if (file) {
                file->matches.emplace(line, true);
                add("[x] ");
            }
            const std::string prefix = std::format("{:>7}:  ", h.line + 1);
            result_lines_[line] = ResultTarget{fh.path, {h.line, h.column}, h.match_end};
            results_highlights_.push_back({offset + prefix.size() + h.text_offset,
                                           offset + prefix.size() + h.text_offset + h.length});
            add(prefix);
            add(h.line_text);
            add("\n");
            if (file) {
                auto after = h.line_text;
                after.replace(h.text_offset, h.length, replace_preview_->replacement);
                add("       ->  ");
                add(after);
                add("\n");
            }
        }
    }
    if (stats.done) {
        const auto skipped = stats.skipped_binary + stats.skipped_large + stats.skipped_other;
        const bool incomplete = stats.truncated || stats.errors != 0 || skipped != 0;
        add(std::format("\n{} matches in {} files ({} files searched){}\n", stats.hits,
                        stats.files_matched, stats.files_searched,
                        stats.truncated ? " — stopped at the limit" : ""));
        if (stats.errors != 0 || skipped != 0) {
            add(std::format(
                "Results incomplete: {} errors; skipped {} binary, {} oversized and {} other "
                "entries.\n",
                stats.errors, stats.skipped_binary, stats.skipped_large, stats.skipped_other));
            for (const auto& issue : stats.issues)
                add(std::format("  {}: {}\n", issue.path, issue.message));
            if (stats.omitted_issues != 0)
                add(std::format("  {} additional issues omitted.\n", stats.omitted_issues));
        }
        search_done_reported_ = true;
        set_status(
            std::format("Find in Files: {} matches in {} files{}", stats.hits, stats.files_matched,
                        incomplete
                            ? std::format(" — incomplete ({} errors, {} skipped{})", stats.errors,
                                          skipped, stats.truncated ? ", match limit" : "")
                            : ""),
            stats.errors != 0 || stats.truncated);
    }
    if (text.empty()) return;
    write_results(doc, doc.text().size(), 0, text);
    set_results_highlights();
}

// Enter / двойной щелчок в результатах: открыть совпадение под кареткой.
void EditorApp::goto_result() {
    const Buffer* rb = workspace_.find(results_buffer_id_);
    if (!rb || result_lines_.empty()) return;
    const auto* focused = dynamic_cast<const ui::EditorWidget*>(host_->focus());
    const ui::EditorWidget* view = buffer_of(focused) == rb ? focused : nullptr;
    if (!view) return;
    const TextSnapshot& text = rb->document().text();
    const std::size_t line = text.line_of_offset(view->controller().selections().primary().head);
    auto it = result_lines_.lower_bound(line);  // строка файла — ведём к его первому совпадению
    if (it == result_lines_.end()) return;
    result_cursor_ = it->first;
    open_result(it->second);
}

// F4 / Shift+F4: следующий/предыдущий результат (по кругу).
void EditorApp::step_result(int direction) {
    if (!workspace_.find(results_buffer_id_) || result_lines_.empty()) return;
    auto it = result_lines_.end();
    if (!result_cursor_) {
        it = direction > 0 ? result_lines_.begin() : std::prev(result_lines_.end());
    } else if (direction > 0) {
        it = result_lines_.upper_bound(*result_cursor_);
        if (it == result_lines_.end()) it = result_lines_.begin();
    } else {
        it = result_lines_.lower_bound(*result_cursor_);
        it = it == result_lines_.begin() ? std::prev(result_lines_.end()) : std::prev(it);
    }
    result_cursor_ = it->first;
    // Каретка во вкладке результатов — на этой строке (видно, где мы).
    if (const Buffer* rb = workspace_.find(results_buffer_id_)) {
        const std::size_t pos = rb->document().text().line_start(it->first);
        for (ui::EditorWidget* v : views_of(*rb))
            v->controller().set_selections(SelectionSet(Selection::caret(pos)));
    }
    open_result(it->second);
}

void EditorApp::open_result(const ResultTarget& t) {
    NavigationRequest request;
    request.target.path = t.path;
    request.target.positions.push_back({t.start, t.end});
    request.origin = navigation_point();
    start_navigation(std::move(request));
}

// "src/main.cpp:42" → {"src/main.cpp", 42}; без числа после ':' — строка не задана.
#endif
std::pair<std::string_view, std::optional<std::size_t>> EditorApp::split_line_suffix(
    std::string_view q) {
    const std::size_t colon = q.rfind(':');
    if (colon == std::string_view::npos) return {q, std::nullopt};
    const std::string_view digits = q.substr(colon + 1);
    std::size_t line = 0;
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), line);
    if (digits.empty()) return {q.substr(0, colon), std::nullopt};
    if (ec != std::errc() || end != digits.data() + digits.size()) return {q, std::nullopt};
    return {q.substr(0, colon), line};
}

// Путь для показа: относительно папки проекта, иначе полный.
#if B3ED_WITH_TOOLS
std::string EditorApp::display_dir(const std::filesystem::path& file) const {
    const std::filesystem::path dir = file.parent_path();
    if (project_) {
        const std::filesystem::path rel = dir.lexically_relative(project_->root_path());
        if (!rel.empty() && *rel.begin() != "..")
            return rel == "." ? std::string() : fs::to_generic_utf8(rel);
    }
    return fs::to_utf8(dir);
}
#endif

void EditorApp::open_goto_file(std::string_view initial) {
#if B3ED_WITH_TOOLS
    if (project_ && index_dirty_) {
        index_->rebuild(project_->root_path(), file_filter_from_settings(*settings_));
        index_dirty_ = false;
    }
#endif
    ui::QuickPanelSpec spec;
    spec.name = "goto_file";
    spec.placeholder = "Go to file  (name:line — to a line,  :line — line in this file)";
    spec.initial_text = std::string(initial);
#if B3ED_WITH_TOOLS
    spec.empty_text = index_->scanning() ? "Indexing files..." : "No matching files";
#else
    spec.empty_text = "No matching open files";
#endif
    spec.items = [this](std::string_view query) { return goto_items(query); };
    spec.on_accept = [this](const ui::QuickItem* item, std::string_view query) {
        const std::optional<std::size_t> target_line = split_line_suffix(query).second;
        if (!item) return ui::QuickAccept::kKeepOpen;
        defer([this, id = item->id, line = target_line] {
            if (id.starts_with('#')) {  // открытый безымянный буфер: "#<id>"
                if (const Buffer* b =
                        workspace_.find(static_cast<std::uint64_t>(std::stoull(id.substr(1)))))
                    activate_existing_view(*b);
            } else if (!id.empty()) {
                open_file(fs::from_utf8(id));
            }
            if (line) goto_line(*line);
        });
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
}

std::vector<ui::QuickItem> EditorApp::goto_items(std::string_view query) const {
    const auto [name_query, line] = split_line_suffix(query);
    std::vector<ui::QuickItem> items;
    if (name_query.empty() && line) {
        const Buffer* b = active_buffer();
        items.push_back(
            {.id = "", .label = std::format("Go to line {}", *line), .detail = b ? b->name() : ""});
        return items;
    }
    // Оценка: совпадение в имени файла весит больше, чем где-то в пути.
    struct Scored {
        ui::QuickItem item;
        int score;
        std::size_t path_len;
    };
    std::vector<Scored> scored;
    const auto consider = [&](ui::QuickItem item, std::string_view rel, int bonus) {
        if (name_query.empty()) {
            scored.push_back({std::move(item), bonus, rel.size()});
            return;
        }
        if (!fuzzy_may_match(name_query, rel)) return;
        if (auto m = fuzzy_match(name_query, item.label)) {
            const int s = m->score + 1000 + bonus;
            item.match = std::move(*m);
            scored.push_back({std::move(item), s, rel.size()});
        } else if (auto mp = fuzzy_match(name_query, rel)) {
            scored.push_back({std::move(item), mp->score + bonus, rel.size()});
        }
    };
    std::set<std::string> open_paths;
    for (const auto& b : workspace_.buffers()) {  // открытые — первыми при пустом запросе
        std::string rel = b->name();
        if (b->path()) {
            if (std::string dir = display_dir(*b->path()); !dir.empty())
                rel = std::move(dir.append(1, '/').append(rel));
        }
        std::string id = b->path() ? fs::to_utf8(*b->path()) : std::format("#{}", b->id());
        if (b->path()) open_paths.insert(id);
        consider({.id = std::move(id),
                  .label = b->name(),
                  .detail = b->path() ? display_dir(*b->path()) : "",
                  .hint = "open"},
                 rel, 2000);
    }
#if B3ED_WITH_TOOLS
    if (project_) {
        const std::filesystem::path& root = index_->root();
        for (const std::string& rel : index_->files()) {
            if (!name_query.empty() && !fuzzy_may_match(name_query, rel))
                continue;  // быстрый отсев
            std::string abs = fs::to_utf8(root / fs::from_utf8(rel));
            if (open_paths.contains(abs)) continue;
            const std::size_t slash = rel.rfind('/');
            ui::QuickItem item{
                .id = std::move(abs),
                .label = slash == std::string::npos ? rel : rel.substr(slash + 1),
                .detail = slash == std::string::npos ? std::string() : rel.substr(0, slash)};
            consider(std::move(item), rel, 0);
            if (name_query.empty() && scored.size() >= kMaxGotoItems) break;
        }
    }
#endif
    const std::size_t keep = std::min(scored.size(), kMaxGotoItems);
    std::partial_sort(scored.begin(), scored.begin() + static_cast<std::ptrdiff_t>(keep),
                      scored.end(), [](const Scored& a, const Scored& b) {
                          if (a.score != b.score) return a.score > b.score;
                          return a.path_len < b.path_len;  // при равенстве — ближе к корню
                      });
    items.reserve(keep);
    for (std::size_t i = 0; i < keep; ++i) items.push_back(std::move(scored[i].item));
    return items;
}

// Перейти к строке (1-based) в активном редакторе.
void EditorApp::goto_line(std::size_t line) {
    ui::EditorController* c = active_editor();
    if (!c) return;
    const TextSnapshot& text = c->document().text();
    const std::size_t target = std::clamp<std::size_t>(line, 1, text.line_count()) - 1;
    c->set_selections(SelectionSet(Selection::caret(text.line_start(target))));
    c->reveal_primary();
}

}  // namespace b3ed::app
