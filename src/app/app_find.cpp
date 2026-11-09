// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/editor_app.hpp"

namespace b3ed::app {

std::optional<ui::FindPanel::Field> EditorApp::find_field() const {
    const ui::FindPanel& p =
        const_cast<MainLayout*>(layout_)
            ->find_panel();  // NOLINT(cppcoreguidelines-pro-type-const-cast): только чтение
    return p.visible() ? p.field_of(host_->focus()) : std::nullopt;
}

// Редактор, в котором ищем: активная вкладка (не поле панели).
ui::EditorController* EditorApp::find_target() const {
    ui::EditorWidget* w = group_->active();
    return w ? &w->controller() : nullptr;
}

void EditorApp::show_find(ui::FindMode mode) {
    ui::FindPanel& panel = layout_->find_panel();
    if (const ui::EditorController* c = find_target()) {
        // Выделение (одна строка) — в поле поиска, как в Sublime/VS Code.
        const Selection& s = c->selections().primary();
        if (!s.empty() && s.length() < 500) {
            const std::string sel = c->document().text().substr(s.start(), s.length());
            if (sel.find('\n') == std::string::npos)
                panel.set_text(ui::FindPanel::Field::kFind, sel);
        }
        find_anchor_ = s.start();
    }
    if (mode == ui::FindMode::kFindInFiles && panel.text(ui::FindPanel::Field::kWhere).empty() &&
        !project_)
        panel.set_status("No folder open: searching open files", false);
    panel.show(mode);
    layout_->set_find_panel_visible(true);
    ui::EditorWidget& field = panel.field(ui::FindPanel::Field::kFind);
    field.controller().set_selections(
        SelectionSet(Selection{0, field.controller().document().text().size()}));
    host_->set_focus(&field);
    find_cache_ = {};
    update_find(false);
}

void EditorApp::close_find() {
    if (highlighted_editor_) highlighted_editor_->set_highlights({});
    highlighted_editor_ = nullptr;
    find_cache_ = {};
    const bool had_focus = find_field().has_value();
    layout_->set_find_panel_visible(false);
    if (had_focus || !host_->focus()) host_->set_focus(group_->active());
}

// Скомпилировать запрос панели (кеш: тот же запрос — та же регулярка). nullptr — ошибка/пусто.
const Finder* EditorApp::compile_find() {
    const FindQuery q = layout_->find_panel().query();
    if (finder_query_ != q) {
        finder_query_ = q;
        finder_.reset();
        auto f = Finder::create(q);
        if (!f) {
            layout_->find_panel().set_status(f.error().message, true);
            return nullptr;
        }
        finder_.emplace(std::move(*f));
    }
    if (!finder_ || q.pattern.empty()) return nullptr;
    return &*finder_;
}

// Подсветить совпадения в активной вкладке; move_selection — поиск по мере набора
// (выделить первое совпадение от места, где начали искать).
void EditorApp::update_find(bool move_selection) {
    ui::FindPanel& panel = layout_->find_panel();
    ui::EditorController* target = find_target();
    if (highlighted_editor_ && highlighted_editor_ != target)
        highlighted_editor_->set_highlights({});
    highlighted_editor_ = target;
    if (!panel.visible() || panel.mode() == ui::FindMode::kFindInFiles || !target) {
        if (target) target->set_highlights({});
        if (panel.mode() == ui::FindMode::kFindInFiles) {
            panel.set_status(
                project_ ? std::format("in {}", project_->root().name) : "in open files", false);
        }
        return;
    }
    const Finder* finder = compile_find();
    if (!finder) {
        target->set_highlights({});
        find_matches_.clear();
        if (finder_ && panel.query().pattern.empty()) panel.set_status("", false);
        return;
    }
    const FindCache key{target, target->document().version(), finder_query_};
    if (key != find_cache_ || move_selection) {
        find_cache_ = key;
        const TextSnapshot& text = target->document().text();
        auto matches = finder->find_all(text, {0, text.size()}, kMaxFindMatches, &find_truncated_);
        if (!matches) {
            panel.set_status(matches.error().message, true);
            return;
        }
        find_matches_ = std::move(*matches);
        target->set_highlights(find_matches_);
        if (move_selection && !find_matches_.empty()) {
            const auto it =
                std::ranges::lower_bound(find_matches_, find_anchor_, {}, &TextRange::start);
            const TextRange m = it != find_matches_.end() ? *it : find_matches_.front();
            target->set_selections(SelectionSet(Selection{m.start, m.end}));
            target->reveal_primary();
        }
    }
    update_find_status();
}

// F3 / Enter в панели: следующее (или предыдущее) совпадение, по кругу.
void EditorApp::find_step(bool forward) {
    ui::EditorController* target = find_target();
    if (!target) return;
    const Finder* finder = compile_find();
    if (!finder) {
        if (!layout_->find_panel().visible()) show_find(ui::FindMode::kFind);
        return;
    }
    const TextSnapshot& text = target->document().text();
    const Selection& s = target->selections().primary();
    auto r = forward ? finder->find_next(text, s.end() > s.start() ? s.end() : s.head, true)
                     : finder->find_prev(text, s.start(), true);
    if (!r) {
        set_status(r.error().message, true);
        return;
    }
    if (!r->has_value()) {
        set_status(std::format("\"{}\" not found", layout_->find_panel().query().pattern), true);
        return;
    }
    const TextRange m = **r;
    const bool wrapped = forward ? m.start < s.start() : m.start > s.start();
    target->set_selections(SelectionSet(Selection{m.start, m.end}));
    target->reveal_primary();
    find_anchor_ = m.start;
    if (layout_->find_panel().visible()) {
        update_find(false);
        update_find_status(wrapped ? "  (wrapped)" : "");
    }
}

// Alt+Enter: все совпадения — мультикурсором.
void EditorApp::find_all() {
    ui::EditorController* target = find_target();
    const Finder* finder = target ? compile_find() : nullptr;
    if (!finder) return;
    const TextSnapshot& text = target->document().text();
    auto matches = finder->find_all(text, {0, text.size()}, kMaxFindMatches);
    if (!matches || matches->empty()) return;
    std::vector<Selection> sels;
    sels.reserve(matches->size());
    for (const TextRange& m : *matches) sels.push_back(Selection{m.start, m.end});
    target->set_selections(SelectionSet(std::move(sels)));
    close_find();
    set_status(std::format("{} selections", matches->size()), false);
}

// Заменить выделенное совпадение и перейти к следующему.
void EditorApp::replace_next() {
    ui::EditorController* target = find_target();
    const Finder* finder = target ? compile_find() : nullptr;
    if (!finder) return;
    const TextSnapshot& text = target->document().text();
    const Selection& s = target->selections().primary();
    auto at = finder->find_next(text, s.start(), false);
    if (at && *at == std::optional<TextRange>(TextRange{s.start(), s.end()})) {
        auto plan =
            finder->plan_replace(text, layout_->find_panel().text(ui::FindPanel::Field::kReplace),
                                 {s.start(), s.end()}, 1);
        if (!plan) {
            set_status(plan.error().message, true);
            return;
        }
        SelectionSet sels(
            Selection::caret(s.start() + (plan->empty() ? 0 : plan->front().text.size())));
        if (auto st = apply_replacements(*target->document_ptr(), sels, *plan); !st) {
            set_status(st.error().message, true);
            return;
        }
        target->set_selections(sels);
    }
    find_step(true);
}

void EditorApp::replace_all() {
    ui::EditorController* target = find_target();
    const Finder* finder = target ? compile_find() : nullptr;
    if (!finder) return;
    const TextSnapshot& text = target->document().text();
    auto plan = finder->plan_replace(
        text, layout_->find_panel().text(ui::FindPanel::Field::kReplace), {0, text.size()});
    if (!plan) {
        set_status(plan.error().message, true);
        return;
    }
    SelectionSet sels = target->selections();
    if (auto st = apply_replacements(*target->document_ptr(), sels, *plan); !st) {
        set_status(st.error().message, true);
        return;
    }
    target->set_selections(sels);
    set_status(std::format("Replaced {} occurrences (one undo step)", plan->size()), false);
    find_cache_ = {};
    update_find(false);
}

void EditorApp::register_find_commands() {
    add_command("find.show", [this] { show_find(ui::FindMode::kFind); });
    add_command("find.show_replace", [this] { show_find(ui::FindMode::kReplace); });
    add_command("find.show_in_files", [this] { show_find(ui::FindMode::kFindInFiles); });
    add_command("find.next", [this] { find_step(true); });
    add_command("find.previous", [this] { find_step(false); });
    add_command("find.all", [this] { find_all(); });
    add_command("find.replace_next", [this] { replace_next(); });
    add_command("find.replace_all", [this] { replace_all(); });
    add_command("find.run_in_files", [this] { run_find_in_files(); });
    add_command("find.toggle_regex", [this] { layout_->find_panel().toggle_regex(); });
    add_command("find.toggle_case", [this] { layout_->find_panel().toggle_case(); });
    add_command("find.toggle_whole_word", [this] { layout_->find_panel().toggle_whole_word(); });
    add_command("find.next_field", [this] { step_find_field(1); });
    add_command("find.previous_field", [this] { step_find_field(-1); });
    add_command("find.close", [this] { close_find(); });
    add_command("find.goto_result", [this] { goto_result(); });
    add_command("find.next_result", [this] { step_result(1); });
    add_command("find.previous_result", [this] { step_result(-1); });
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
    ui::FindPanel& panel = layout_->find_panel();
    const FindQuery query = panel.query();
    if (query.pattern.empty()) return;
    auto finder = Finder::create(query);
    if (!finder) {
        panel.set_status(finder.error().message, true);
        return;
    }
    const std::string where = panel.text(ui::FindPanel::Field::kWhere);
    const std::filesystem::path root = project_ ? project_->root_path() : std::filesystem::path();
    std::map<std::filesystem::path, TextSnapshot> open;
    for (const auto& b : workspace_.buffers())
        if (b->path()) open.emplace(*b->path(), b->document().snapshot());

    Buffer& rb = results_buffer();
    if (!activate_existing_view(rb)) open_view(rb);
    std::string flags;
    if (query.regex) flags += ", regex";
    if (query.case_sensitive) flags += ", case sensitive";
    if (query.whole_word) flags += ", whole word";
    std::string scope = where;
    if (scope.empty()) scope = project_ ? project_->root().name : std::string("open files");
    write_results(rb.document(), 0, rb.document().text().size(),
                  std::format("Searching for \"{}\" in {}{}\n", query.pattern, scope, flags));
    result_lines_.clear();
    results_highlights_.clear();
    result_cursor_.reset();
    set_results_highlights();
    search_done_reported_ = false;
    search_->start(std::move(*finder),
                   parse_where(where, root, file_filter_from_settings(*settings_)),
                   std::move(open));
    close_find();
    if (const auto views = views_of(rb); !views.empty()) host_->set_focus(views.front());
    set_status("Searching...", false);
}

std::string EditorApp::display_path(const std::filesystem::path& p) const {
    if (project_) {
        const auto rel = p.lexically_relative(project_->root_path());
        if (!rel.empty() && *rel.begin() != "..") return rel.generic_string();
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
        add(display_path(fh.path) + ":\n");
        for (const LineHit& h : fh.hits) {
            const std::string prefix = std::format("{:>7}:  ", h.line + 1);
            result_lines_[line] = ResultTarget{fh.path, h.line, h.column, h.length};
            results_highlights_.push_back({offset + prefix.size() + h.text_offset,
                                           offset + prefix.size() + h.text_offset + h.length});
            add(prefix);
            add(h.line_text);
            add("\n");
        }
    }
    if (stats.done) {
        add(std::format("\n{} matches in {} files ({} files searched){}\n", stats.hits,
                        stats.files_matched, stats.files_searched,
                        stats.truncated ? " — stopped at the limit" : ""));
        search_done_reported_ = true;
        set_status(
            std::format("Find in Files: {} matches in {} files", stats.hits, stats.files_matched),
            false);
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
    if (result_lines_.empty()) return;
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
    open_file(t.path);
    ui::EditorController* c = find_target();
    if (!c) return;
    const TextSnapshot& text = c->document().text();
    const std::size_t start = std::min(text.line_start(t.line) + t.column, text.size());
    c->set_selections(SelectionSet(Selection{start, std::min(start + t.length, text.size())}));
    c->reveal_primary();
    host_->set_focus(group_->active());
}

// "src/main.cpp:42" → {"src/main.cpp", 42}; без числа после ':' — строка не задана.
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
std::string EditorApp::display_dir(const std::filesystem::path& file) const {
    const std::filesystem::path dir = file.parent_path();
    if (project_) {
        const std::filesystem::path rel = dir.lexically_relative(project_->root_path());
        if (!rel.empty() && *rel.begin() != "..")
            return rel == "." ? std::string() : rel.generic_string();
    }
    return fs::to_utf8(dir);
}

void EditorApp::open_goto_file(std::string_view initial) {
    if (project_ && index_dirty_) {
        index_->rebuild(project_->root_path(), file_filter_from_settings(*settings_));
        index_dirty_ = false;
    }
    ui::QuickPanelSpec spec;
    spec.name = "goto_file";
    spec.placeholder = "Go to file  (name:line — to a line,  :line — line in this file)";
    spec.initial_text = std::string(initial);
    spec.empty_text = index_->scanning() ? "Indexing files..." : "No matching files";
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
