// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Git в окне: отметки изменённых строк в гаттере (дифф с текстом из git считается здесь, по
// снапшоту — без запуска git при наборе), blame текущей строки в строке состояния, цвет имён
// в дереве по статусу, переход между изменениями и откат изменения. Сам git — в фоне
// (workspace/git).

#include "app/editor_app.hpp"

namespace b3ed::app {
namespace {

constexpr auto kDiffDelay = std::chrono::milliseconds(120);   // отметки — почти сразу после правки
constexpr auto kBlameDelay = std::chrono::milliseconds(800);  // blame — после паузы в наборе
constexpr std::size_t kMaxDiffBytes = std::size_t{8} << 20U;   // больше — без отметок

ui::TreeDecoration decoration_of(git::FileStatus s) {
    switch (s) {
        case git::FileStatus::kModified:
        case git::FileStatus::kDeleted: return ui::TreeDecoration::kModified;
        case git::FileStatus::kAdded:
        case git::FileStatus::kUntracked: return ui::TreeDecoration::kAdded;
        case git::FileStatus::kIgnored: return ui::TreeDecoration::kIgnored;
        case git::FileStatus::kConflict: return ui::TreeDecoration::kConflict;
    }
    return ui::TreeDecoration::kNone;
}

std::int64_t unix_now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

}  // namespace

bool EditorApp::git_enabled() const { return git_ && settings_->get_bool("git"); }

void EditorApp::git_track(const Buffer& b, bool force) {
    if (!git_enabled() || !b.path() || b.scratch()) return;
    if (!force && git_buffers_.contains(b.id())) return;
    const auto root = git::find_root(*b.path());
    if (!root) {
        git_buffers_.erase(b.id());
        return;
    }
    std::error_code ec;
    git_buffers_[b.id()].git_dir = std::filesystem::is_directory(*root / ".git", ec) ? *root / ".git" : std::filesystem::path();
    git_->request_base(b.id(), *b.path(),
                       settings_->get_string("git_diff_base") == "head" ? git::DiffBase::kHead : git::DiffBase::kIndex);
}

void EditorApp::git_forget(std::uint64_t buffer) {
    git_buffers_.erase(buffer);
    if (git_blame_view_ == buffer) git_blame_view_.reset();
}

void EditorApp::git_refresh() {
    if (!git_enabled()) {
        // Выключили: отметки и цвета — прочь.
        for (const auto& [id, gb] : git_buffers_)
            if (const Buffer* b = workspace_.find(id))
                for (ui::EditorWidget* v : views_of(*b)) v->view().set_line_changes({});
        git_buffers_.clear();
        git_marks_.clear();
        git_subtrees_.clear();
        ++git_status_revision_;
        return;
    }
    for (const auto& b : workspace_.buffers()) git_track(*b, true);
    git_request_status();
}

void EditorApp::git_request_status() {
    git_project_dir_.clear();
    if (!git_enabled() || !project_) return;
    if (const auto root = git::find_root(project_->root_path())) {
        std::error_code ec;
        if (std::filesystem::is_directory(*root / ".git", ec)) git_project_dir_ = *root / ".git";
        git_->request_status(*root);
    }
}

void EditorApp::git_poll() {
    if (!git_) return;
    git::GitService::Results r = git_->take();
    if (!r.error.empty()) set_status(r.error, false);
    for (auto& base : r.bases) {
        const auto it = git_buffers_.find(base.buffer);
        if (it == git_buffers_.end()) continue;
        it->second.base = std::move(base.text);
        it->second.base_known = true;
        it->second.diff_version.reset();  // пересчитать отметки
        git_diff_due_ = Clock::now();
    }
    for (auto& blame : r.blames) {
        const auto it = git_buffers_.find(blame.buffer);
        if (it == git_buffers_.end()) continue;
        it->second.blame = std::move(blame.lines);
        it->second.blame_version = blame.version;
        if (git_blame_view_ == blame.buffer) {
            git_blame_view_.reset();
            if (const Buffer* b = workspace_.find(blame.buffer)) git_open_blame_view(*b);
        }
        force_redraw_ = true;
    }
    for (const auto& status : r.statuses) {
        git_marks_.clear();
        git_subtrees_.clear();
        for (const auto& [rel, st] : status.entries) {
            const ui::TreeDecoration d = decoration_of(st);
            std::string_view p = rel;
            const bool dir = p.ends_with('/');
            if (dir) p.remove_suffix(1);
            const std::filesystem::path abs = (status.root / fs::from_utf8(p)).lexically_normal();
            if (fs::AtomicFile::is_temporary_name(fs::to_utf8(abs.filename()))) continue;
            if (dir) {
                git_subtrees_.emplace_back(abs, d);
            } else {
                git_marks_[abs] = d;
            }
            // Каталоги с изменениями внутри — тоже цветом (игнорируемое родителей не красит).
            if (d == ui::TreeDecoration::kIgnored) continue;
            for (std::filesystem::path up = abs.parent_path(); up.has_relative_path() && up != status.root.lexically_normal();
                 up = up.parent_path()) {
                auto [m, inserted] = git_marks_.try_emplace(up, ui::TreeDecoration::kModified);
                if (!inserted && m->second != ui::TreeDecoration::kConflict && d == ui::TreeDecoration::kConflict)
                    m->second = d;
            }
        }
        ++git_status_revision_;
    }
}

void EditorApp::git_update(Clock::time_point now) {
    if (git_buffers_.empty()) return;
    // Отметки: правка — пересчёт с небольшой задержкой (серия нажатий — один пересчёт).
    bool pending = false;
    for (auto& [id, gb] : git_buffers_) {
        const Buffer* b = workspace_.find(id);
        if (!b || !gb.base_known || gb.diff_version == b->document().version()) continue;
        pending = true;
        if (git_diff_due_ && now < *git_diff_due_) continue;
        gb.diff_version = b->document().version();
        const TextSnapshot& text = b->document().text();
        if (!gb.base || text.size() > kMaxDiffBytes) {
            gb.changes.clear();  // нет в git (новый файл) — отметок нет, статус — в дереве
        } else {
            gb.changes = diff_lines(*gb.base, text.text());
        }
        git_apply_changes(*b);
    }
    if (pending && !git_diff_due_) git_diff_due_ = now + kDiffDelay;
    if (!pending) git_diff_due_.reset();

    // Blame активного файла — для строки состояния, после паузы в наборе.
    const Buffer* active = active_buffer();
    const auto it = active ? git_buffers_.find(active->id()) : git_buffers_.end();
    if (it == git_buffers_.end() || !it->second.base || !settings_->get_bool("git_blame_status_bar")) {
        git_blame_due_.reset();
        return;
    }
    GitBuffer& gb = it->second;
    const std::uint64_t version = active->document().version();
    if (gb.blame_version == version || gb.blame_requested == version) return;
    if (!git_blame_due_) {
        git_blame_due_ = now + kBlameDelay;
        return;
    }
    if (now < *git_blame_due_ || !active->path()) return;
    git_blame_due_.reset();
    gb.blame_requested = version;
    git_->request_blame(active->id(), *active->path(), active->document().snapshot(), active->document().line_ending(),
                        version);
}

void EditorApp::git_apply_changes(const Buffer& b) {
    const auto it = git_buffers_.find(b.id());
    for (ui::EditorWidget* v : views_of(b))
        v->view().set_line_changes(it != git_buffers_.end() ? it->second.changes : std::vector<LineChange>{});
}

const std::vector<LineChange>* EditorApp::git_current_changes(const Buffer& b) {
    const auto it = git_buffers_.find(b.id());
    if (it == git_buffers_.end()) {
        set_status(b.path() ? std::format("{} is not in a git repository", b.name()) : "Not a file", false);
        return nullptr;
    }
    GitBuffer& gb = it->second;
    if (!gb.base_known) {
        set_status("Git: still reading the file from the repository", false);
        return nullptr;
    }
    if (!gb.base) {
        set_status(std::format("{} is new: not in git yet", b.name()), false);
        return nullptr;
    }
    if (gb.diff_version != b.document().version()) {
        gb.diff_version = b.document().version();
        gb.changes = diff_lines(*gb.base, b.document().text().text());
        git_apply_changes(b);
    }
    return &gb.changes;
}

std::string EditorApp::git_blame_text() const {
    const ui::EditorWidget* view = group_->active();
    const Buffer* b = buffer_of(view);
    if (!b || !settings_->get_bool("git_blame_status_bar")) return {};
    const auto it = git_buffers_.find(b->id());
    if (it == git_buffers_.end() || it->second.blame_version != b->document().version()) return {};
    const std::size_t line = b->document().text().line_of_offset(view->controller().selections().primary().head);
    if (line >= it->second.blame.size()) return {};
    const git::BlameLine& bl = it->second.blame[line];
    if (bl.uncommitted) return "Uncommitted changes";
    if (bl.commit.empty()) return {};
    return std::format("{}, {} · {}", bl.author, git::relative_time(bl.time, unix_now()), bl.summary);
}

ui::TreeDecoration EditorApp::git_decoration(const std::filesystem::path& path) const {
    if (const auto it = git_marks_.find(path); it != git_marks_.end()) return it->second;
    for (const auto& [dir, d] : git_subtrees_)
        if (file_ops::relocated(path, dir, dir)) return d;
    return ui::TreeDecoration::kNone;
}

// Без обращений к диску: вызывается после каждой пачки событий (каталоги известны заранее).
std::vector<std::filesystem::path> EditorApp::git_watch_dirs() const {
    std::vector<std::filesystem::path> dirs;
    if (!git_enabled()) return dirs;
    if (project_ && !git_project_dir_.empty()) dirs.push_back(git_project_dir_);
    for (const auto& [id, gb] : git_buffers_)
        if (!gb.git_dir.empty()) dirs.push_back(gb.git_dir);
    return dirs;
}

// ---- команды
void EditorApp::git_goto_change(int direction) {
    ui::EditorWidget* view = group_->active();
    const Buffer* b = buffer_of(view);
    const std::vector<LineChange>* current = b ? git_current_changes(*b) : nullptr;
    if (!current) return;
    if (current->empty()) {
        set_status("No changes", false);
        return;
    }
    const std::vector<LineChange>& changes = *current;
    ui::EditorController& c = view->controller();
    const TextSnapshot& text = c.document().text();
    const std::size_t line = text.line_of_offset(c.selections().primary().head);
    const LineChange* target = nullptr;
    if (direction > 0) {
        for (const LineChange& ch : changes)
            if (ch.line > line) {
                target = &ch;
                break;
            }
        if (!target) target = &changes.front();  // по кругу
    } else {
        for (const LineChange& ch : changes)
            if (ch.line + std::max<std::size_t>(ch.count, 1) <= line) target = &ch;
        if (!target) target = &changes.back();
    }
    const std::size_t to = std::min(target->line, text.line_count() - 1);
    c.set_selections(SelectionSet(Selection::caret(text.line_start(to))));
    c.reveal_primary();
    const std::size_t index = static_cast<std::size_t>(target - changes.data()) + 1;
    set_status(std::format("Change {} of {}", index, changes.size()), false);
}

// Вернуть изменение под кареткой к тексту из git (одна правка, Ctrl+Z — обратно).
void EditorApp::git_revert_change() {
    ui::EditorWidget* view = group_->active();
    Buffer* b = buffer_of(view);
    const std::vector<LineChange>* changes = b ? git_current_changes(*b) : nullptr;
    if (!changes) return;
    const auto it = git_buffers_.find(b->id());
    const std::optional<std::string>& base = it->second.base;
    if (!base) return;
    ui::EditorController& c = view->controller();
    const TextSnapshot& text = c.document().text();
    const std::size_t line = text.line_of_offset(c.selections().primary().head);
    const auto ch = std::ranges::find_if(*changes, [&](const LineChange& x) {
        return x.kind == LineChange::Kind::kDeleted ? x.line == line || x.line == line + 1
                                                    : line >= x.line && line < x.line + x.count;
    });
    if (ch == changes->end()) {
        set_status("No change at the caret", false);
        return;
    }
    // Тексты — строки, разделённые '\n' (как в диффе): кусок заменяет строки [line, line+count)
    // текущего текста строками [base_line, base_line+base_count) исходного.
    std::vector<std::string_view> base_lines;
    for (std::string_view rest = *base;;) {
        const std::size_t nl = rest.find('\n');
        base_lines.push_back(rest.substr(0, nl));
        if (nl == std::string_view::npos) break;
        rest.remove_prefix(nl + 1);
    }
    std::string joined;
    for (std::size_t i = ch->base_line; i < ch->base_line + ch->base_count && i < base_lines.size(); ++i) {
        if (i > ch->base_line) joined.push_back('\n');
        joined += base_lines[i];
    }
    const std::size_t n = text.line_count();
    std::size_t start = 0;
    std::size_t end = 0;
    std::string replacement;
    if (ch->count > 0 && ch->base_count > 0) {  // изменено: содержимое строк, переводы строк — те же
        start = text.line_start(ch->line);
        end = text.line_end(ch->line + ch->count - 1);
        replacement = std::move(joined);
    } else if (ch->count == 0) {  // удалено: вставить строки обратно
        if (ch->line < n) {
            start = end = text.line_start(ch->line);
            replacement = joined + "\n";
        } else {
            start = end = text.size();
            replacement = "\n" + joined;
        }
    } else if (ch->line + ch->count < n) {  // добавлено: убрать строки вместе с их переводами
        start = text.line_start(ch->line);
        end = text.line_start(ch->line + ch->count);
    } else {  // добавлено в конце: убрать и перевод строки перед ними
        start = ch->line > 0 ? text.line_start(ch->line) - 1 : 0;
        end = text.size();
    }
    if (const Status st = c.document_ptr()->replace(start, end - start, replacement); !st) {
        set_status(st.error().message, true);
        return;
    }
    c.set_selections(SelectionSet(Selection::caret(start)));
    set_status("Reverted the change (undo restores it)", false);
}

void EditorApp::git_blame_file() {
    const Buffer* b = active_buffer();
    const auto it = b ? git_buffers_.find(b->id()) : git_buffers_.end();
    if (it == git_buffers_.end() || !it->second.base || !b->path()) {
        set_status(b && b->path() ? std::format("{} is not in git", b->name()) : "Not a file in git", true);
        return;
    }
    if (it->second.blame_version == b->document().version()) {
        git_open_blame_view(*b);
        return;
    }
    git_blame_view_ = b->id();  // откроется, когда blame придёт
    it->second.blame_requested = b->document().version();
    git_->request_blame(b->id(), *b->path(), b->document().snapshot(), b->document().line_ending(),
                        b->document().version());
    set_status("Running git blame...", false);
}

// Blame всего файла — отдельной вкладкой: «хеш автор дата │ строка».
void EditorApp::git_open_blame_view(const Buffer& b) {
    const auto it = git_buffers_.find(b.id());
    if (it == git_buffers_.end()) return;
    const std::vector<git::BlameLine>& lines = it->second.blame;
    const TextSnapshot& text = b.document().text();
    std::size_t author_w = 0;
    for (const git::BlameLine& l : lines) author_w = std::max(author_w, std::min<std::size_t>(utf8::length(l.author), 20));
    std::string out;
    for (std::size_t i = 0; i < lines.size() && i < text.line_count(); ++i) {
        const git::BlameLine& l = lines[i];
        std::string author = l.uncommitted ? std::string("(uncommitted)") : l.author;
        while (utf8::length(author) > 20) author.pop_back();
        while (!author.empty() && (static_cast<unsigned char>(author.back()) & 0xC0U) == 0x80U) author.pop_back();
        const std::size_t pad = author_w > utf8::length(author) ? author_w - utf8::length(author) : 0;
        const std::string date =
            l.uncommitted ? std::string(10, ' ')
                          : std::format("{:%Y-%m-%d}", std::chrono::sys_seconds(std::chrono::seconds(l.time)));
        out += std::format("{:8} {}{} {} │ {}\n", l.uncommitted ? std::string() : l.commit.substr(0, 8), author,
                           std::string(pad, ' '), date, text.line(i));
    }
    const std::string name = std::format("Blame: {}", b.name());
    for (const auto& other : workspace_.buffers()) {
        if (!other->path() && other->name() == name) {  // уже открыт — заменить текст
            Document& doc = other->document();
            doc.set_read_only(false);
            (void)doc.replace(0, doc.text().size(), out);
            doc.set_read_only(true);
            activate_existing_view(*other);
            return;
        }
    }
    Buffer& view = workspace_.new_untitled(out);
    view.set_display_name(name);
    view.set_scratch(true);
    view.document().set_read_only(true);
    open_view(view);
    set_status({}, false);
}

void EditorApp::register_git_commands() {
    add_command("git.next_change", [this] { git_goto_change(1); });
    add_command("git.previous_change", [this] { git_goto_change(-1); });
    add_command("git.revert_change", [this] { git_revert_change(); });
    add_command("git.blame_file", [this] { git_blame_file(); });
    add_command("git.refresh", [this] { git_refresh(); });
}

}  // namespace b3ed::app
