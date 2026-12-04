// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/editor_app.hpp"

namespace b3ed::app {

// Открыть папку по команде пользователя: у папки своя сессия — окно переключается на неё.
void EditorApp::open_folder(const std::filesystem::path& path) {
    if (const auto status = fs::check_path_support(path); !status) {
        report_problem(status.error().message);
        return;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(path, ec)) {
        report_problem(std::format("{}: not a folder", fs::to_utf8(path)));
        return;
    }
    if (session_ && !same_folder(session_folder_, path)) {
        switch_session(path);
        return;
    }
    set_project(path);
}

void EditorApp::close_folder() {
    if (!project_) return;
    if (session_ && session_folder_) {
        switch_session(std::nullopt);
        return;
    }
    clear_project();
}

bool EditorApp::same_folder(const std::optional<std::filesystem::path>& a,
                            const std::filesystem::path& b) {
    std::error_code ec;
    return a && std::filesystem::equivalent(*a, b, ec);
}

std::optional<std::filesystem::path> EditorApp::project_settings_file() const {
    if (!project_) return std::nullopt;
    return project_->root_path() / ".b3ed" / "settings.json";
}

// Папка проекта в окне: настройки проекта (до дерева — его фильтр из них), дерево.
void EditorApp::set_project(const std::filesystem::path& path) {
    if (const auto status = fs::check_path_support(path); !status) {
        report_problem(status.error().message);
        return;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(path, ec)) {
        report_problem(std::format("{}: not a folder", fs::to_utf8(path)));
        return;
    }
    const std::filesystem::path settings_file = path / ".b3ed" / "settings.json";
    project_settings_mtime_ = fs::modification_time(settings_file);
    report_settings_load(settings_->load_file(config::Layer::kProject, settings_file));
    project_ = std::make_unique<ProjectTree>(path, file_filter_from_settings(*settings_));
    // Старый обход отменяется сразу; новый нужен только при открытии Ctrl+P.
    index_->rebuild({}, {});
    index_dirty_ = true;
    sidebar_key_ = {};
    git_request_status();
    layout_->set_sidebar_visible(true);
    set_status(std::format("Opened folder {}", project_->root().name), false);
}

void EditorApp::clear_project() {
    if (!project_) return;
    if (host_->focus() == &layout_->sidebar()) host_->set_focus(group_->active());
    project_.reset();
    project_settings_mtime_.reset();
    settings_->clear_layer(config::Layer::kProject);
    index_->rebuild({}, {});
    layout_->set_sidebar_visible(false);
    sidebar_key_ = {};
}

ProjectTree::Node* EditorApp::sidebar_node(std::size_t row) const {
    if (!project_) return nullptr;
    const auto& rows = project_->rows();
    return row < rows.size() ? rows[row] : nullptr;
}

// Строки дерева — из модели; перестраиваются, только если модель или активный файл изменились.
void EditorApp::update_sidebar() {
    ui::TreeView& tree = layout_->sidebar();
    const Buffer* active = active_buffer();
    const std::filesystem::path active_path =
        active && active->path() ? *active->path() : std::filesystem::path();
    const SidebarKey key{project_ ? project_->revision() : 0, git_status_revision_, project_.get(), active_path};
    if (key == sidebar_key_) return;
    sidebar_key_ = key;
    if (!project_) {
        tree.set_rows({});
        std::vector<std::string> hint{"No folder opened."};
        hint.push_back(std::format("Open Folder: {}", key_hint("app.open_folder")));
        tree.set_empty_hint(std::move(hint));
        return;
    }
    std::set<std::filesystem::path> active_ancestors;
    for (auto parent = active_path.parent_path(); !parent.empty();) {
        active_ancestors.insert(parent);
        auto next = parent.parent_path();
        if (parent == project_->root_path() || next == parent) break;
        parent = std::move(next);
    }
    std::vector<ui::TreeRow> rows;
    for (const ProjectTree::Node* n : project_->rows()) {
        rows.push_back({.depth = n->depth,
                        .label = n->name,
                        .expandable = n->is_dir,
                        .expanded = n->expanded,
                        .current = !n->is_dir && !active_path.empty() && n->path == active_path,
                        .contains_current = n->is_dir && !n->expanded && active_ancestors.contains(n->path),
                        .decoration = git_decoration(n->path),
                        .icon = icon_theme_.icon_for(n->name, n->is_dir, n->expanded),});
    }
    tree.set_rows(std::move(rows));
}

void EditorApp::sidebar_toggle(std::size_t row) {
    if (ProjectTree::Node* n = sidebar_node(row); n && n->is_dir) {
        project_->toggle(*n);
        if (!n->error.empty()) set_status(n->error, true);
    }
}

// Enter/щелчок: каталог — раскрыть/свернуть, файл — открыть и перейти в него.
void EditorApp::sidebar_open(std::size_t row) {
    const ProjectTree::Node* n = sidebar_node(row);
    if (!n) return;
    if (n->is_dir) {
        sidebar_toggle(row);
        return;
    }
    open_file(n->path);
    host_->set_focus(group_->active());
}

void EditorApp::focus_sidebar() {
    if (!layout_->sidebar_visible()) layout_->set_sidebar_visible(true);
    ui::TreeView& tree = layout_->sidebar();
    update_sidebar();
    if (!tree.selected() && !tree.rows().empty()) {
        // Выделить текущий файл (или корень).
        std::size_t index = 0;
        for (std::size_t i = 0; i < tree.rows().size(); ++i)
            if (tree.rows()[i].current) index = i;
        tree.select(index);
    }
    host_->set_focus(&tree);
}

void EditorApp::reveal_in_sidebar() {
    const Buffer* b = active_buffer();
    if (!project_ || !b || !b->path()) return;
    const ProjectTree::Node* node = project_->reveal(*b->path());
    if (!node) {
        set_status(std::format("{} is not in the open folder", b->name()), true);
        return;
    }
    layout_->set_sidebar_visible(true);
    update_sidebar();
    const auto& rows = project_->rows();
    if (const auto it = std::ranges::find(rows, node); it != rows.end())
        layout_->sidebar().select(static_cast<std::size_t>(it - rows.begin()));
}

// Над чем работают команды file.*: строка дерева, если команда пришла из него (фокус в
// дереве, его контекстное меню, палитра, открытая из дерева), иначе файл активной вкладки.
std::optional<std::filesystem::path> EditorApp::file_target() const {
    const ui::Widget* tree = &layout_->sidebar();
    const bool from_tree = host_->focus() == tree || focus_after_quick_ == tree;
    if (from_tree) {
        if (const auto i = layout_->sidebar().selected())
            if (const ProjectTree::Node* n = sidebar_node(*i)) return n->path;
    }
    if (const Buffer* b = active_buffer(); b && b->path()) return b->path();
    return std::nullopt;
}

// Каталог для «нового файла здесь»: выбранный каталог, каталог выбранного файла, корень папки.
std::optional<std::filesystem::path> EditorApp::target_dir() const {
    if (const auto t = file_target()) {
        std::error_code ec;
        return std::filesystem::is_directory(*t, ec) ? *t : t->parent_path();
    }
    if (project_) return project_->root_path();
    return std::nullopt;
}

bool EditorApp::is_project_root(const std::filesystem::path& p) const {
    std::error_code ec;
    return project_ && std::filesystem::equivalent(p, project_->root_path(), ec);
}

// Запрос имени на быстрой панели: action — операция с файлами (ошибка — панель остаётся
// открытой с сообщением), then — после закрытия панели (открыть файл, выделить в дереве).
void EditorApp::prompt_path(std::string name, std::string placeholder,
                            const std::filesystem::path& base, const std::string& initial,
                            std::size_t select_len, std::string verb,
                            std::function<Status(const std::filesystem::path&)> action,
                            std::function<void(const std::filesystem::path&)> then) {
    ui::QuickPanelSpec spec;
    spec.name = std::move(name);
    spec.placeholder = std::move(placeholder);
    spec.initial_text = initial;
    spec.items = [this, base, verb = std::move(verb)](std::string_view query) {
        std::vector<ui::QuickItem> items;
        auto p = file_ops::resolve_name(base, query);
        if (!p) {
            items.push_back({.id = "", .label = p.error().message});
            return items;
        }
        std::error_code ec;
        const bool exists = std::filesystem::exists(std::filesystem::symlink_status(*p, ec));
        items.push_back({.id = "ok",
                         .label = std::format("{} {}", verb, display_path(*p)),
                         .detail = exists ? "already exists" : ""});
        return items;
    };
    spec.on_accept = [this, base, action = std::move(action), then = std::move(then)](
                         const ui::QuickItem*, std::string_view query) {
        auto p = file_ops::resolve_name(base, query);
        if (!p) {
            quick_->set_message(p.error().message, true);
            return ui::QuickAccept::kKeepOpen;
        }
        if (const Status st = action(*p); !st) {
            quick_->set_message(st.error().message, true);
            return ui::QuickAccept::kKeepOpen;
        }
        touch_session();
        defer([then, path = *p] { then(path); });
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
    // Выделено имя без расширения — набор сразу заменяет его (как в проводниках).
    if (select_len > 0)
        quick_->input().controller().set_selections(SelectionSet(Selection::range(0, select_len)));
}

// Дерево — заново (не дожидаясь наблюдателя), путь — раскрыт и выделен.
void EditorApp::reveal_path(const std::filesystem::path& p) {
    if (!project_) return;
    project_->refresh();
    index_dirty_ = true;
    const ProjectTree::Node* node = project_->reveal(p);
    update_sidebar();
    const auto& rows = project_->rows();
    if (const auto it = std::ranges::find(rows, node); node && it != rows.end())
        layout_->sidebar().select(static_cast<std::size_t>(it - rows.begin()));
}

void EditorApp::file_new(bool folder) {
    const auto dir = target_dir();
    if (!dir) {
        if (!folder) new_file();  // ни папки, ни файла: обычный безымянный
        return;
    }
    prompt_path(
        folder ? "new_folder" : "new_file",
        folder ? "New folder name (a/b creates both)"
               : "New file name (sub/dirs/name.txt creates folders)",
        *dir, "", 0, folder ? "Create folder" : "Create file",
        [folder](const std::filesystem::path& p) {
            return folder ? file_ops::create_folder(p) : file_ops::create_file(p);
        },
        [this, folder](const std::filesystem::path& p) {
            reveal_path(p);
            if (!folder) {
                open_file(p);
                host_->set_focus(group_->active());
            }
        });
}

void EditorApp::file_rename() {
    const auto target = file_target();
    if (!target) return;
    if (is_project_root(*target)) {
        set_status("The project folder cannot be renamed from inside: close it first", true);
        return;
    }
    std::error_code ec;
    const bool dir = std::filesystem::is_directory(*target, ec);
    const std::string name = fs::to_utf8(target->filename());
    const std::size_t stem = dir ? name.size() : fs::to_utf8(target->stem()).size();
    prompt_path(
        "rename", "New name or path (sub/name moves it)", target->parent_path(), name, stem,
        "Rename to",
        [this, from = *target](const std::filesystem::path& to) -> Status {
            if (saving_path(from) || saving_path(to))
                return Error{0, "Saving is in progress; try renaming after it finishes"};
            if (auto st = file_ops::move(from, to); !st) return st;
            navigation_history_.relocate(from, to);
            for (Buffer* b : workspace_.relocate(from, to)) {
                attach_syntax(*b);
                git_track(*b, true);
                lsp_detach(b->id());  // другой путь — другой документ у сервера
                lsp_attach(*b);
            }
            set_status(std::format("Renamed to {}", display_path(to)), false);
            return {};
        },
        [this](const std::filesystem::path& p) { reveal_path(p); });
}

void EditorApp::file_duplicate() {
    const auto target = file_target();
    if (!target || is_project_root(*target)) return;
    const std::string name = fs::to_utf8(file_ops::copy_name(*target).filename());
    std::error_code ec;
    const bool dir = std::filesystem::is_directory(*target, ec);
    const std::size_t stem =
        dir ? name.size() : fs::to_utf8(std::filesystem::path(fs::from_utf8(name)).stem()).size();
    prompt_path(
        "duplicate", "Name of the copy", target->parent_path(), name, stem, "Copy to",
        [from = *target](const std::filesystem::path& to) { return file_ops::duplicate(from, to); },
        [this, dir](const std::filesystem::path& p) {
            reveal_path(p);
            if (!dir) open_file(p);
        });
}

// Удаление — только в корзину и после подтверждения; без корзины — отдельный вопрос.
void EditorApp::file_delete() {
    const auto target = file_target();
    if (!target) return;
    if (is_project_root(*target)) {
        set_status("The project folder itself cannot be deleted from the side bar", true);
        return;
    }
    confirm_delete(*target, false);
}

void EditorApp::confirm_delete(const std::filesystem::path& target, bool permanent) {
    ui::QuickPanelSpec spec;
    spec.name = "confirm_delete";
    spec.placeholder =
        permanent ? "Moving to trash failed — delete permanently?" : "Move to trash?";
    spec.items = [this, target, permanent](std::string_view) {
        std::vector<ui::QuickItem> items;
        items.push_back(
            {.id = "yes",
             .label = std::format(
                 "{} {}", permanent ? "Delete permanently (cannot be undone):" : "Move to Trash:",
                 display_path(target))});
        items.push_back({.id = "no", .label = "Cancel"});
        return items;
    };
    spec.on_accept = [this, target, permanent](const ui::QuickItem* item, std::string_view) {
        if (item && item->id == "yes")
            defer([this, target, permanent] { delete_path(target, permanent); });
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
}

void EditorApp::delete_path(const std::filesystem::path& target, bool permanent) {
    if (saving_path(target)) {
        set_status("Saving is in progress; try deleting after it finishes", true);
        return;
    }
    if (permanent) {
        std::error_code ec;
        std::filesystem::remove_all(target, ec);
        if (ec) {
            set_status(std::format("Cannot delete {}: {}", display_path(target), ec.message()),
                       true);
            return;
        }
    } else if (const Status st = fs::move_to_trash(target); !st) {
        B3ED_WARN("{}", st.error().message);
        confirm_delete(target, true);
        return;
    }
    set_status(
        std::format("{} {}", permanent ? "Deleted" : "Moved to trash:", display_path(target)),
        false);
    if (project_) {
        project_->refresh();
        index_dirty_ = true;
    }
    // Открытые файлы остаются (их можно сохранить снова) — с пометкой «удалён на диске».
    for (const auto& b : workspace_.buffers())
        if (b->path() && file_ops::relocated(*b->path(), target, target)) check_external_change(*b);
}

void EditorApp::copy_target_path(bool relative) {
    const auto target = file_target();
    if (!target) return;
    std::string text = fs::to_utf8(*target);
    if (relative && project_) {
        const auto rel = target->lexically_relative(project_->root_path());
        if (!rel.empty() && *rel.begin() != "..") text = fs::to_generic_utf8(rel);
    }
    clipboard_.set_text(text);
    set_status(std::format("Copied {}", text), false);
}

void EditorApp::find_in_folder() {
    const auto dir = target_dir();
    if (!dir) return;
    std::string where = fs::to_utf8(*dir);
    if (project_) {
        const auto rel = dir->lexically_relative(project_->root_path());
        if (!rel.empty() && *rel.begin() != "..")
            where = rel == "." ? std::string() : fs::to_generic_utf8(rel) + "/";
    }
    show_find(ui::FindMode::kFindInFiles);
    layout_->find_panel().set_text(ui::FindPanel::Field::kWhere, where);
}

// Строку дерева бросили: каталог под мышью (у файла — его каталог, мимо строк — корень).
std::optional<std::size_t> EditorApp::tree_drop_row(float x, float y) const {
    if (!project_) return std::nullopt;
    const ui::TreeView& tree = layout_->sidebar();
    if (!tree.contains(x, y)) return std::nullopt;
    const auto& rows = project_->rows();
    const auto row = tree.row_at_point(x, y);
    const ProjectTree::Node* node = row && *row < rows.size() ? rows[*row] : rows.front();
    if (!node->is_dir && node->parent) node = node->parent;
    const auto it = std::ranges::find(rows, node);
    return it != rows.end() ? std::optional(static_cast<std::size_t>(it - rows.begin()))
                            : std::nullopt;
}

void EditorApp::drop_tree_row(std::size_t row, std::size_t dir_row) {
    const ProjectTree::Node* from = sidebar_node(row);
    const ProjectTree::Node* dir = sidebar_node(dir_row);
    if (!from || !dir || !from->parent || from->parent == dir)
        return;  // корень не двигаем; на место — ничего
    const std::filesystem::path src = from->path;
    const std::filesystem::path dst = dir->path / src.filename();
    if (saving_path(src) || saving_path(dst)) {
        set_status("Saving is in progress; try moving after it finishes", true);
        return;
    }
    if (const Status st = file_ops::move(src, dst); !st) {
        set_status(st.error().message, true);
        return;
    }
    for (Buffer* b : workspace_.relocate(src, dst)) {
        attach_syntax(*b);
        git_track(*b, true);
        lsp_detach(b->id());
        lsp_attach(*b);
    }
    set_status(std::format("Moved to {}", display_path(dst)), false);
    touch_session();
    reveal_path(dst);
}

void EditorApp::register_file_ops_commands() {
    add_command("file.new_file", [this] { file_new(false); });
    add_command("file.new_folder", [this] { file_new(true); });
    add_command("file.rename", [this] { file_rename(); });
    add_command("file.duplicate", [this] { file_duplicate(); });
    add_command("file.delete", [this] { file_delete(); });
    add_command("file.copy_path", [this] { copy_target_path(false); });
    add_command("file.copy_relative_path", [this] { copy_target_path(true); });
    add_command("file.find_in_folder", [this] { find_in_folder(); });
    add_command("sidebar.context_menu", [this] {
        ui::TreeView& tree = layout_->sidebar();
        if (host_->focus() != &tree || !tree.selected()) return;
        const render::Rect r = tree.row_rect(*tree.selected());
        open_context_menu("context.sidebar", r.x + (r.w / 3), r.bottom());
    });
}

void EditorApp::register_sidebar_commands() {
    const auto tree_cmd = [this](auto fn) {
        return [this, fn] {
            if (host_->focus() == &layout_->sidebar()) fn(layout_->sidebar());
        };
    };
    add_command("sidebar.select_next", tree_cmd([](ui::TreeView& t) { t.move_selection(1); }));
    add_command("sidebar.select_previous", tree_cmd([](ui::TreeView& t) { t.move_selection(-1); }));
    add_command("sidebar.page_down", tree_cmd([](ui::TreeView& t) { t.move_page(1); }));
    add_command("sidebar.page_up", tree_cmd([](ui::TreeView& t) { t.move_page(-1); }));
    add_command("sidebar.select_first", tree_cmd([](ui::TreeView& t) { t.select_edge(false); }));
    add_command("sidebar.select_last", tree_cmd([](ui::TreeView& t) { t.select_edge(true); }));
    add_command("sidebar.expand", tree_cmd([this](ui::TreeView& t) { sidebar_expand(t); }));
    add_command("sidebar.collapse", tree_cmd([this](ui::TreeView& t) { sidebar_collapse(t); }));
    add_command("sidebar.open", tree_cmd([this](ui::TreeView& t) {
                    if (const auto i = t.selected()) sidebar_open(*i);
                }));
    add_command("sidebar.focus_editor", [this] { host_->set_focus(group_->active()); });
}

// Вправо: свёрнутый каталог — раскрыть, раскрытый — к первому ребёнку.
void EditorApp::sidebar_expand(ui::TreeView& t) {
    const std::optional<std::size_t> selected = t.selected();
    if (!selected) return;
    const std::size_t i = *selected;
    const ProjectTree::Node* n = sidebar_node(i);
    if (!n || !n->is_dir) return;
    if (!n->expanded) {
        sidebar_toggle(i);
    } else if (!n->children.empty()) {
        t.select(i + 1);
    }
}

// Влево: раскрытый каталог — свернуть, иначе — к родителю.
void EditorApp::sidebar_collapse(ui::TreeView& t) {
    const std::optional<std::size_t> selected = t.selected();
    if (!selected) return;
    const std::size_t i = *selected;
    const ProjectTree::Node* n = sidebar_node(i);
    if (!n) return;
    if (n->is_dir && n->expanded) {
        sidebar_toggle(i);
        return;
    }
    if (!n->parent) return;
    const auto& rows = project_->rows();
    if (const auto it = std::ranges::find(rows, n->parent); it != rows.end())
        t.select(static_cast<std::size_t>(it - rows.begin()));
}

}  // namespace b3ed::app
