// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Приложение: окно с меню, деревом проекта, вкладками, строкой состояния и оверлеями
// (палитра команд, встроенные диалоги, выпадающие меню). Сшивает платформу, буферы
// (Workspace), папку проекта (ProjectTree), дерево виджетов, кеймап, меню, команды,
// настройки и автосохранение. Без сети и телеметрии — никогда.

#include "app/gui_app.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <thread>
#include <charconv>
#include <set>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

#include "app/main_layout.hpp"
#include "config/settings.hpp"
#include "config/settings_file.hpp"
#include "core/document.hpp"
#include "core/indent.hpp"
#include "core/log.hpp"
#include "core/utf8.hpp"
#include "platform/fs.hpp"
#include "platform/window/window.hpp"
#include "render/gl.hpp"
#include "render/png.hpp"
#include "render/renderer.hpp"
#include "render/text/font.hpp"
#include "render/text/font_set.hpp"
#include "render/text/glyph_cache.hpp"
#include "ui/app_commands.hpp"
#include "ui/contexts.hpp"
#include "ui/editor_commands.hpp"
#include "ui/editor_group.hpp"
#include "ui/editor_widget.hpp"
#include "ui/font_measurer.hpp"
#include "ui/keymap.hpp"
#include "ui/menu.hpp"
#include "ui/path_picker.hpp"
#include "ui/quick_panel.hpp"
#include "ui/widget.hpp"
#include "platform/file_watcher.hpp"
#include "core/find.hpp"
#include "syntax/highlighter.hpp"
#include "workspace/file_index.hpp"
#include "workspace/file_ops.hpp"
#include "workspace/project_search.hpp"
#include "workspace/project_tree.hpp"
#include "workspace/session.hpp"
#include "workspace/workspace.hpp"

namespace b3ed::app {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto kConfirmWindow = 3s;  // повторное нажатие подтверждает потерю правок
constexpr std::size_t kMaxPrimarySelection = std::size_t{1} << 20;
constexpr std::size_t kMaxRecentCommands = 20;
// Сессия пишется в фоне не чаще, чем раз в столько после действий пользователя (и при выходе).
constexpr auto kSessionSaveDelay = 2s;

constexpr std::string_view kWelcome =
    "b3ed — be free editor\n"
    "\n"
    "Usage: b3ed [file or folder...] [--font <name|path>] [--font-size <px>]\n"
    "\n"
    "Ctrl+Shift+P command palette · Ctrl+O open file · Ctrl+K Ctrl+O open folder · Ctrl+B side bar\n"
    "Ctrl+N new file · Ctrl+S save · Ctrl+Shift+S save as · Ctrl+W close · Ctrl+Tab next tab\n"
    "Ctrl+Z / Ctrl+Shift+Z undo / redo · Ctrl+D next occurrence · Ctrl+Q quit\n";

// Опции редактора из настроек для языка файла (+ определение отступов по содержимому).
ui::EditorOptions editor_options_from_settings(const TextSnapshot& text, const config::Settings& s,
                                               std::string_view language) {
    const IndentStyle configured{.use_tabs = !s.get_bool("translate_tabs_to_spaces", language),
                                 .width = static_cast<int>(s.get_int("tab_size", language))};
    return ui::EditorOptions{
        .indent = s.get_bool("detect_indentation", language) ? detect_indentation(text, configured) : configured,
        .auto_indent = s.get_bool("auto_indent", language),
        .scroll_margin_lines = static_cast<float>(s.get_int("scroll_margin", language)),
        .scroll_beyond_last_line = s.get_bool("scroll_past_end", language),
        .word_wrap = s.get_bool("word_wrap", language),
    };
}

FileFilter file_filter_from_settings(const config::Settings& s) {
    return FileFilter{.folder_exclude = s.get_strings("folder_exclude_patterns"),
                      .file_exclude = s.get_strings("file_exclude_patterns")};
}

// Раскладка сплитов: виджет ↔ сессия (одна и та же форма дерева).
SessionLayout to_session_layout(const ui::SplitShape& shape) {
    SessionLayout out;
    out.row = shape.row;
    out.weights.assign(shape.weights.begin(), shape.weights.end());
    for (const ui::SplitShape& c : shape.children) out.children.push_back(to_session_layout(c));
    return out;
}

ui::SplitShape to_split_shape(const SessionLayout& layout) {
    ui::SplitShape out;
    out.row = layout.row;
    for (const double w : layout.weights) out.weights.push_back(static_cast<float>(w));
    for (const SessionLayout& c : layout.children) out.children.push_back(to_split_shape(c));
    return out;
}

// Время изменения файла — числом для session.json (сравнивается только с самим собой).
std::optional<std::int64_t> mtime_ticks(const std::optional<std::filesystem::file_time_type>& t) {
    if (!t) return std::nullopt;
    return static_cast<std::int64_t>(t->time_since_epoch().count());
}

// Буфер обмена ОС для редакторов.
class PlatformClipboard final : public ui::Clipboard {
public:
    explicit PlatformClipboard(platform::Platform& p) noexcept : platform_(&p) {}
    std::string text() override { return platform_->clipboard_text(); }
    void set_text(std::string_view text) override { platform_->set_clipboard_text(text); }
    std::string primary_text() override { return platform_->primary_selection_text(); }
    void set_primary_text(std::string_view text) override { platform_->set_primary_selection_text(text); }

private:
    platform::Platform* platform_;
};

// Трассировка этапов запуска (уровень debug): цель — первый кадр < 150 мс.
class StartupTrace {
public:
    void mark(std::string_view stage) {
        const auto now = Clock::now();
        B3ED_DEBUG("startup: {:<14} +{:6.1f} ms (total {:6.1f} ms)", stage,
                   std::chrono::duration<double, std::milli>(now - last_).count(),
                   std::chrono::duration<double, std::milli>(now - start_).count());
        last_ = now;
    }

private:
    Clock::time_point start_ = Clock::now();
    Clock::time_point last_ = start_;
};

class EditorApp {
public:
    EditorApp(platform::Platform& platform, platform::Window& window, render::Renderer& renderer,
              render::FontSet fonts, config::Settings& settings, GuiOptions options, StartupTrace trace)
        : platform_(&platform),
          window_(&window),
          renderer_(&renderer),
          glyphs_(renderer),
          fonts_(std::move(fonts)),
          settings_(&settings),
          measurer_(fonts_, static_cast<int>(settings.get_int("tab_size"))),
          clipboard_(platform),
          options_(std::move(options)),
          trace_(trace) {
        build_widgets();
        // Фоновые потоки будят цикл событий через Platform::wake (потокобезопасно).
        watcher_ = std::make_unique<platform::FileWatcher>([p = platform_] { p->wake(); });
        index_ = std::make_unique<FileIndex>([p = platform_] { p->wake(); });
        search_ = std::make_unique<ProjectSearch>([p = platform_] { p->wake(); });
        syntax_ = std::make_unique<syntax::SyntaxService>([p = platform_] { p->wake(); });
        layout_->find_panel().on_query_changed = [this] { update_find(true); };
        settings_changed_ = settings_->on_change().connect([this](const std::vector<std::string>& keys) {
            apply_settings(keys);
        });
        if (options_.settings_file) settings_mtime_ = fs::modification_time(*options_.settings_file);
        configure_auto_save();
        layout_->set_menu_bar_visible(settings_->get_bool("menu_bar"));
        layout_->set_sidebar_width(static_cast<float>(settings_->get_int("sidebar_width")) * window_->display_scale());

        const auto st = ui::register_editor_commands(registry_, [this] { return active_editor(); });
        B3ED_VERIFY_MSG(st.has_value(), "editor commands registered twice");
        register_app_commands();
        register_contexts();
        load_keymap();
        load_menu();

        layout();
        // Сессия: папки из аргументов (последней), иначе — последняя сессия.
        std::optional<std::filesystem::path> folder_arg;
        for (const auto& path : options_.files) {
            std::error_code ec;
            if (std::filesystem::is_directory(path, ec)) folder_arg = path;
        }
        if (!options_.no_session && !options_.screenshot) start_session(folder_arg);
        // Аргументы: файлы — вкладками (активна последняя), каталог — папкой проекта.
        for (const auto& path : options_.files) {
            std::error_code ec;
            if (std::filesystem::is_directory(path, ec)) {
                if (!project_ || !std::filesystem::equivalent(project_->root_path(), path, ec)) set_project(path);
            } else {
                open_file(path);
            }
        }
        if (workspace_.buffers().empty() && !project_) open_view(workspace_.new_untitled(kWelcome));
        if (ui::EditorWidget* e = group_->active())
            e->controller().scroll_to(0, options_.scroll_lines * measurer_.line_height());
        host_->set_focus(group_->active());

        for (const std::string& cmd : options_.exec) run_exec(cmd);
        window_->start_text_input();
        after_events();
    }

    // Сообщение об ошибке в статус-баре (например, о проблеме в settings.json).
    void show_error(std::string text) { set_status(std::move(text), true); }

    int run() {
        for (;;) {
            if (needs_redraw()) {
                draw();
                if (!first_frame_done_) {
                    trace_.mark("first frame");
                    first_frame_done_ = true;
                }
                if (options_.screenshot) return save_screenshot(*options_.screenshot);
                window_->swap_buffers();
            }
            auto ev = platform_->wait_event(next_timeout());
            while (ev) {
                handle(*ev);
                if (quit_) return 0;
                ev = platform_->poll_event();  // разбираем всю очередь перед отрисовкой
            }
            after_events();
            if (quit_) return 0;
        }
    }

private:
    // ================================================================ виджеты
    void build_widgets() {
        auto root = std::make_unique<MainLayout>(measurer_, glyphs_, clipboard_);
        layout_ = root.get();
        split_ = &root->split();
        host_ = std::make_unique<ui::WidgetHost>(std::move(root));
        split_->on_group_created = [this](ui::EditorGroup& g) { configure_group(g); };
        group_ = split_->groups().front();
        configure_group(*group_);

        quick_ = std::make_unique<ui::QuickPanel>(measurer_, glyphs_, clipboard_);
        quick_->on_mouse_accept = [this] { pending_overlay_accept_ = true; };
        popup_ = std::make_unique<ui::MenuPopup>(measurer_);
        popup_->on_activate = [this](std::size_t) { pending_overlay_accept_ = true; };

        ui::MenuBar& bar = layout_->menu_bar();
        bar.on_click = [this](std::size_t i) { menu_open_ && *menu_open_ == i ? close_overlay() : open_menu(i, false); };
        bar.on_caption_hover = [this](std::size_t i) {
            if (menu_open_ && *menu_open_ != i) open_menu(i, false);  // открытое меню следует за мышью
        };

        ui::TreeView& tree = layout_->sidebar();
        tree.on_toggle = [this](std::size_t i) { sidebar_toggle(i); };
        tree.on_activate = [this](std::size_t i) { sidebar_open(i); };
        tree.on_context_menu = [this](std::size_t, float x, float y) { pending_context_menu_ = std::pair{x, y}; };
        tree.on_drag = [this](std::size_t, float x, float y) { layout_->sidebar().set_drop_target(tree_drop_row(x, y)); };
        tree.on_drop = [this](std::size_t row, float x, float y) {
            layout_->sidebar().set_drop_target(std::nullopt);
            const auto target = tree_drop_row(x, y);
            if (target) pending_tree_drop_ = std::pair{row, *target};
        };
    }

    // Новая группа (сплит): заголовки вкладок, закрытие по ×, подсказка пустой группы.
    void configure_group(ui::EditorGroup& g) {
        g.set_tab_provider([this](const ui::EditorWidget& e) { return tab_info(e); });
        g.on_close_requested = [this](ui::EditorWidget& e) { close_view(e); };
        g.on_new_requested = [this, &g] {
            group_ = &g;
            new_file();
        };
        g.on_clicked = [this, &g] { group_ = &g; };
        g.on_tab_drag = [this](ui::EditorWidget&, float x, float y) { split_->set_drop_highlight(split_->drop_target(x, y)); };
        g.on_tab_drop = [this](ui::EditorWidget& view, float x, float y) {
            split_->set_drop_highlight(std::nullopt);
            // Перенос удаляет вид (а может, и группу) под мышью — после обработки события.
            if (auto target = split_->drop_target(x, y)) pending_tab_drop_ = PendingTabDrop{&view, *target};
        };
        g.set_empty_hint(empty_hint_);
    }

    // Вкладку бросили: на полосу — на это место, в середину группы — в неё, к краю — в новый сплит.
    void drop_tab(ui::EditorWidget& view, const ui::TabDropTarget& target) {
        ui::EditorGroup* source = group_of(&view);
        const auto groups = split_->groups();
        if (!source || !buffer_of(&view) || std::ranges::find(groups, target.group) == groups.end()) return;
        if (target.split) {
            if (target.group == source && source->editors().size() < 2) return;  // единственную — некуда
            move_view_to(view, split_->split(*target.group, *target.split));
            return;
        }
        if (target.group == source) {
            source->move(view, target.index.value_or(source->editors().size()));
            source->activate(view);
            group_ = source;
            return;
        }
        move_view_to(view, *target.group, target.index);
    }

    // ---- сплиты
    static std::optional<ui::SplitDirection> parse_direction(const json::Object& args) {
        const json::Value* v = args.find("direction");
        const std::string* s = v ? v->as_string() : nullptr;
        if (!s) return std::nullopt;
        if (*s == "left") return ui::SplitDirection::kLeft;
        if (*s == "right") return ui::SplitDirection::kRight;
        if (*s == "up") return ui::SplitDirection::kUp;
        if (*s == "down") return ui::SplitDirection::kDown;
        return std::nullopt;
    }

    // Новый вид показывает то же место, что исходный (курсоры, прокрутка).
    static void copy_view_state(const ui::EditorWidget& from, ui::EditorWidget& to) {
        to.controller().set_selections(from.controller().selections());
        to.controller().scroll_to(from.controller().scroll_x(), from.controller().scroll_y());
    }

    // Разделить активную группу: в новой — второй вид того же файла (как в VS Code).
    void split_active(ui::SplitDirection direction) {
        const ui::EditorWidget* source = group_->active();
        ui::EditorGroup& created = split_->split(*group_, direction);
        group_ = &created;
        if (Buffer* b = buffer_of(source)) {
            ui::EditorWidget& view = open_view(*b);
            copy_view_state(*source, view);
        }
        host_->set_focus(created.active());
    }

    void focus_group(ui::EditorGroup* g) {
        if (!g) return;
        group_ = g;
        host_->set_focus(g->active());  // пустая группа — фокуса нет, но новые файлы откроются в ней
    }

    // Перенести активную вкладку в соседнюю группу (нет соседа — создать сплит).
    void move_view(ui::SplitDirection direction) {
        ui::EditorWidget* view = group_->active();
        if (!buffer_of(view)) return;
        ui::EditorGroup* target = split_->neighbor(*group_, direction);
        if (!target) {
            if (group_->editors().size() < 2) return;  // единственную вкладку переносить некуда
            target = &split_->split(*group_, direction);
        }
        move_view_to(*view, *target);
    }

    // index — место вкладки в целевой группе (nullopt — справа от активной).
    void move_view_to(ui::EditorWidget& view, ui::EditorGroup& target, std::optional<std::size_t> index = std::nullopt) {
        Buffer* b = buffer_of(&view);
        if (!b || group_of(&view) == &target) return;
        group_ = &target;
        ui::EditorWidget* moved = nullptr;
        for (ui::EditorWidget* v : views_of(*b))
            if (group_of(v) == &target) moved = v;  // в группе уже есть вид этого файла
        if (moved) {
            if (index) target.move(*moved, *index);
            target.activate(*moved);
        } else {
            moved = &open_view(*b, index);
            copy_view_state(view, *moved);
        }
        remove_view(view);  // буфер остаётся открытым; пустая группа закроется
        host_->set_focus(moved);
    }

    // Все вкладки — в первую группу, сплиты закрываются.
    void join_groups() {
        const auto groups = split_->groups();
        ui::EditorGroup* first = groups.front();
        for (std::size_t i = 1; i < groups.size(); ++i)
            for (ui::EditorWidget* v : std::vector<ui::EditorWidget*>(groups[i]->editors())) {
                bool duplicate = false;
                for (const ui::EditorWidget* other : views_of(*buffer_of(v))) duplicate |= group_of(other) == first;
                if (duplicate) {
                    remove_view(*v);
                } else {
                    move_view_to(*v, *first);
                }
            }
        focus_group(first);
    }

    // Группа, в которой лежит вид (редактор — прямой ребёнок группы).
    static ui::EditorGroup* group_of(const ui::EditorWidget* view) {
        return view ? dynamic_cast<ui::EditorGroup*>(view->parent()) : nullptr;
    }

    // Все виды (вкладки) во всех группах.
    std::vector<ui::EditorWidget*> all_views() const {
        std::vector<ui::EditorWidget*> out;
        for (const ui::EditorGroup* g : split_->groups()) out.insert(out.end(), g->editors().begin(), g->editors().end());
        return out;
    }

    void register_contexts() {
        state_context_.add("overlay_visible", [this] { return json::Value(!overlay_name().empty()); });
        state_context_.add("overlay_name", [this] { return json::Value(overlay_name()); });
        state_context_.add("sidebar_visible", [this] { return json::Value(layout_->sidebar_visible()); });
        state_context_.add("sidebar_has_focus", [this] { return json::Value(host_->focus() == &layout_->sidebar()); });
        state_context_.add("folder_open", [this] { return json::Value(project_ != nullptr); });
        state_context_.add("find_panel_visible", [this] { return json::Value(layout_->find_panel().visible()); });
        state_context_.add("find_panel_has_focus", [this] { return json::Value(find_field().has_value()); });
        state_context_.add("find_panel_field", [this] {
            static constexpr std::array<std::string_view, 3> kNames{"find", "replace", "where"};
            const auto f = find_field();
            return json::Value(f ? std::string(kNames[static_cast<std::size_t>(*f)]) : std::string());
        });
        state_context_.add("find_panel_mode", [this] {
            switch (layout_->find_panel().mode()) {
                case ui::FindMode::kFind: return json::Value("find");
                case ui::FindMode::kReplace: return json::Value("replace");
                case ui::FindMode::kFindInFiles: break;
            }
            return json::Value("in_files");
        });
        state_context_.add("find_regex", [this] { return json::Value(layout_->find_panel().query().regex); });
        state_context_.add("find_case_sensitive", [this] { return json::Value(layout_->find_panel().query().case_sensitive); });
        state_context_.add("find_whole_word", [this] { return json::Value(layout_->find_panel().query().whole_word); });
        state_context_.add("view_is_find_results", [this] {
            const auto* w = dynamic_cast<const ui::EditorWidget*>(host_->focus());
            const Buffer* b = buffer_of(w);
            return json::Value(b && b->id() == results_buffer_id_);
        });
        const std::vector<std::string> registered = state_context_.keys();
        for (const std::string_view key : ui::kAppStateKeys)
            B3ED_VERIFY_MSG(std::ranges::find(registered, key) != registered.end(), "state context key without a value");
        B3ED_VERIFY_MSG(registered.size() == ui::kAppStateKeys.size(), "state key missing in kAppStateKeys");
        // Порядок цепочки не важен: ключи у провайдеров не пересекаются.
        contexts_.add(state_context_);
        contexts_.add(editor_context_);
        contexts_.add(language_context_);
        contexts_.add(settings_context_);
    }

    std::string overlay_name() const {
        if (menu_open_) return "menu";
        if (context_menu_) return "context_menu";
        if (quick_->is_open()) return quick_->name();
        return {};
    }

    void layout() {
        const render::Rect window{0, 0, static_cast<float>(window_->pixel_width()),
                                  static_cast<float>(window_->pixel_height())};
        host_->set_bounds(window);
        if (quick_->is_open()) quick_->place(window);
        if (menu_open_) place_menu_popup();
    }

    // ================================================================ буферы и виды
    Buffer* buffer_of(const ui::EditorWidget* view) const {
        const auto it = buffer_of_.find(view);
        return it == buffer_of_.end() ? nullptr : it->second;
    }

    // Редактор, к которому применяются команды editor.*: в фокусе (вкладка или поле ввода
    // быстрой панели), иначе активная вкладка; nullptr — вкладок нет.
    ui::EditorController* active_editor() {
        if (auto* w = dynamic_cast<ui::EditorWidget*>(host_->focus())) return &w->controller();
        ui::EditorWidget* active = group_->active();
        return active ? &active->controller() : nullptr;
    }
    Buffer* active_buffer() const { return buffer_of(group_->active()); }

    std::vector<ui::EditorWidget*> views_of(const Buffer& b) const {
        std::vector<ui::EditorWidget*> out;
        std::ranges::copy_if(all_views(), std::back_inserter(out),
                             [&](const ui::EditorWidget* e) { return buffer_of(e) == &b; });
        return out;
    }

    // Новый вид буфера — вкладкой в активной группе (index — место; по умолчанию справа от активной).
    ui::EditorWidget& open_view(Buffer& b, std::optional<std::size_t> index = std::nullopt) {
        if (!saved_connections_.contains(b.id()))
            saved_connections_[b.id()] = b.on_saved().connect([this](const std::filesystem::path& path) { on_saved(path); });
        auto editor = std::make_unique<ui::EditorWidget>(
            b.document_ptr(), measurer_, clipboard_, glyphs_,
            editor_options_from_settings(b.document().text(), *settings_, language_id(b)));
        editor->set_caret_blink(settings_->get_bool("caret_blink"));
        ui::EditorWidget* view = editor.get();
        if (b.id() == results_buffer_id_) {
            view->on_double_click = [this] { pending_goto_result_ = true; };
            view->controller().set_highlights(results_highlights_);
        }
        buffer_of_[view] = &b;  // до add: группа сразу спросит заголовок вкладки
        group_->add(std::move(editor), index);
        attach_syntax(b);
        return *view;
    }

    // Сохранён файл: settings.json и т. п. применяются сразу, дерево видит новые файлы.
    void on_saved(const std::filesystem::path& path) {
        for (const auto& b : workspace_.buffers())
            if (b->path() && *b->path() == path) attach_syntax(*b);  // «Сохранить как» дало имя — язык мог появиться
        std::error_code ec;
        if (options_.settings_file && std::filesystem::equivalent(path, *options_.settings_file, ec)) reload_config(true);
        if (const auto file = keybindings_file(); file && std::filesystem::equivalent(path, *file, ec)) reload_config(true);
        if (const auto file = menu_file(); file && std::filesystem::equivalent(path, *file, ec)) load_menu();
        if (const auto file = project_settings_file(); file && std::filesystem::equivalent(path, *file, ec)) reload_config(true);
        if (project_ && !project_->reveal(path)) project_->refresh();
    }

    // Открыть файл (уже открытый — переключиться на его вкладку).
    void open_file(const std::filesystem::path& path) {
        auto opened = workspace_.open(path);
        if (!opened) {
            report_problem(opened.error().message);
            return;
        }
        Buffer& b = *opened->buffer;
        if (!opened->opened && activate_existing_view(b)) return;
        open_view(b);
        if (!b.load_warning().empty()) report_problem(b.load_warning());
    }

    // Уже открыт: вид в активной группе — переключиться на него; иначе — перейти в группу,
    // где он открыт. false — видов нет.
    bool activate_existing_view(const Buffer& b) {
        const auto views = views_of(b);
        if (views.empty()) return false;
        ui::EditorWidget* target = views.front();
        for (ui::EditorWidget* v : views)
            if (group_of(v) == group_) target = v;
        activate_view(*target);
        return true;
    }

    void activate_view(ui::EditorWidget& view) {
        if (ui::EditorGroup* g = group_of(&view)) {
            group_ = g;
            g->activate(view);
        }
    }

    void new_file() { open_view(workspace_.new_untitled()); }

    // Закрыть вкладку; force — без вопросов о несохранённом.
    void close_view(ui::EditorWidget& view, bool force = false) {
        Buffer* b = buffer_of(&view);
        if (!b) return;
        const bool last_view = views_of(*b).size() == 1;
        if (last_view && !force && !may_discard({b}, std::format("close:{}", b->id()), "app.close_file")) return;
        remove_view(view);
        if (last_view) {
            saved_connections_.erase(b->id());
            highlighters_.erase(b->id());
            syntax_override_.erase(b->id());
            languages_.erase(b->id());
            workspace_.close(*b);
        }
        if (!host_->focus() && !overlay_open()) host_->set_focus(group_->active());
    }

    void remove_view(ui::EditorWidget& view) {
        if (last_focused_view_ == &view) last_focused_view_ = nullptr;
        if (focus_before_blur_ == &view) focus_before_blur_ = nullptr;
        if (focus_before_menu_ == &view) focus_before_menu_ = nullptr;
        if (focus_after_quick_ == &view) focus_after_quick_ = nullptr;
        if (last_primary_owner_ == &view.controller()) last_primary_owner_ = nullptr;
        // Поиск помнит редактор с подсветкой совпадений: иначе update_find пишет в удалённый вид.
        if (highlighted_editor_ == &view.controller()) highlighted_editor_ = nullptr;
        if (find_cache_.editor == &view.controller()) find_cache_ = {};
        if (pending_tab_drop_ && pending_tab_drop_->view == &view) pending_tab_drop_.reset();
        ui::EditorGroup* g = group_of(&view);
        if (!g) return;
        (void)g->remove(view);  // активной становится последняя использованная
        buffer_of_.erase(&view);
        // Опустевший сплит закрывается (последняя группа остаётся всегда).
        if (g->empty() && split_->groups().size() > 1) {
            ui::EditorGroup* next = split_->neighbor(*g, ui::SplitDirection::kLeft);
            if (!next) next = split_->neighbor(*g, ui::SplitDirection::kUp);
            split_->remove(*g);
            if (!next) next = split_->groups().front();
            if (group_ == g) group_ = next;
            if (!host_->focus() && !overlay_open()) host_->set_focus(next->active());
        }
    }

    void close_all() {
        std::vector<Buffer*> all;
        for (const auto& b : workspace_.buffers()) all.push_back(b.get());
        if (!may_discard(all, "close_all", "app.close_all")) return;
        for (ui::EditorWidget* e : all_views()) close_view(*e, true);
    }

    // Можно ли закрыть буферы без потери правок? С автосохранением — сначала сохраняем.
    // Иначе — подтверждение повторным вызовом той же команды в течение kConfirmWindow.
    bool may_discard(const std::vector<Buffer*>& buffers, const std::string& what, std::string_view command) {
        const auto now = Clock::now();
        std::vector<const Buffer*> unsaved;
        for (Buffer* b : buffers) {
            if (b->is_modified() && b->auto_save().enabled() && b->path() && !b->auto_save().conflict())
                report_auto_save(b->auto_save_now(now, composing(*b)));
            if (b->is_modified()) unsaved.push_back(b);
        }
        if (unsaved.empty()) return true;
        if (confirm_ && confirm_->what == what && now - confirm_->at <= kConfirmWindow) {
            confirm_.reset();
            return true;
        }
        confirm_ = Confirm{what, now};
        const std::string subject = unsaved.size() == 1 ? std::format("Unsaved changes in {}", unsaved.front()->name())
                                                        : std::format("{} files have unsaved changes", unsaved.size());
        set_status(std::format("{}. Press {} again to discard them, {} to save", subject, key_hint(command),
                               key_hint(unsaved.size() == 1 ? "app.save" : "app.save_all")),
                   true);
        return false;
    }

    // Сочетание команды для подсказок ("Ctrl+W") или, если его нет, её заголовок.
    std::string key_hint(std::string_view command, const json::Object& args = {}) const {
        if (auto keys = keymap_.shortcut_for(command, args)) return ui::display_keys(*keys);
        const commands::CommandInfo* info = registry_.find(command);
        return info ? std::format("\"{}\"", info->title) : std::string(command);
    }

    // Набор IME в одном из видов буфера — не сохраняем посреди композиции.
    bool composing(const Buffer& b) const {
        return std::ranges::any_of(views_of(b), [](const ui::EditorWidget* e) { return !e->controller().preedit().empty(); });
    }

    ui::TabInfo tab_info(const ui::EditorWidget& view) const {
        const Buffer* b = buffer_of(&view);
        if (!b) return {.title = "?", .detail = {}, .modified = false};
        ui::TabInfo info{.title = b->name(), .detail = {}, .modified = b->is_modified()};
        // Одноимённые файлы различаем по каталогу.
        if (b->path()) {
            const bool ambiguous = std::ranges::any_of(workspace_.buffers(), [&](const auto& other) {
                return other.get() != b && other->name() == info.title;
            });
            if (ambiguous) info.detail = fs::to_utf8(b->path()->parent_path().filename());
        }
        return info;
    }

    // ================================================================ папка проекта
    // Открыть папку по команде пользователя: у папки своя сессия — окно переключается на неё.
    void open_folder(const std::filesystem::path& path) {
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

    void close_folder() {
        if (!project_) return;
        if (session_ && session_folder_) {
            switch_session(std::nullopt);
            return;
        }
        clear_project();
    }

    static bool same_folder(const std::optional<std::filesystem::path>& a, const std::filesystem::path& b) {
        std::error_code ec;
        return a && std::filesystem::equivalent(*a, b, ec);
    }

    std::optional<std::filesystem::path> project_settings_file() const {
        if (!project_) return std::nullopt;
        return project_->root_path() / ".b3ed" / "settings.json";
    }

    // Папка проекта в окне: настройки проекта (до дерева — его фильтр из них), дерево, индекс.
    void set_project(const std::filesystem::path& path) {
        std::error_code ec;
        if (!std::filesystem::is_directory(path, ec)) {
            report_problem(std::format("{}: not a folder", fs::to_utf8(path)));
            return;
        }
        const std::filesystem::path settings_file = path / ".b3ed" / "settings.json";
        project_settings_mtime_ = fs::modification_time(settings_file);
        report_settings_load(settings_->load_file(config::Layer::kProject, settings_file));
        project_ = std::make_unique<ProjectTree>(path, file_filter_from_settings(*settings_));
        index_->rebuild(project_->root_path(), file_filter_from_settings(*settings_));
        index_dirty_ = false;
        sidebar_key_ = {};
        layout_->set_sidebar_visible(true);
        set_status(std::format("Opened folder {}", project_->root().name), false);
    }

    void clear_project() {
        if (!project_) return;
        if (host_->focus() == &layout_->sidebar()) host_->set_focus(group_->active());
        project_.reset();
        project_settings_mtime_.reset();
        settings_->clear_layer(config::Layer::kProject);
        index_->rebuild({}, {});
        layout_->set_sidebar_visible(false);
        sidebar_key_ = {};
    }

    ProjectTree::Node* sidebar_node(std::size_t row) const {
        if (!project_) return nullptr;
        const auto& rows = project_->rows();
        return row < rows.size() ? rows[row] : nullptr;
    }

    // Строки дерева — из модели; перестраиваются, только если модель или активный файл изменились.
    void update_sidebar() {
        ui::TreeView& tree = layout_->sidebar();
        const Buffer* active = active_buffer();
        const std::filesystem::path active_path = active && active->path() ? *active->path() : std::filesystem::path();
        const SidebarKey key{project_ ? project_->revision() : 0, project_.get(), active_path};
        if (key == sidebar_key_) return;
        sidebar_key_ = key;
        if (!project_) {
            tree.set_rows({});
            std::vector<std::string> hint{"No folder opened."};
            hint.push_back(std::format("Open Folder: {}", key_hint("app.open_folder")));
            tree.set_empty_hint(std::move(hint));
            return;
        }
        std::vector<ui::TreeRow> rows;
        for (const ProjectTree::Node* n : project_->rows()) {
            rows.push_back({.depth = n->depth, .label = n->name, .expandable = n->is_dir, .expanded = n->expanded,
                            .current = !n->is_dir && !active_path.empty() && n->path == active_path});
        }
        tree.set_rows(std::move(rows));
    }

    void sidebar_toggle(std::size_t row) {
        if (ProjectTree::Node* n = sidebar_node(row); n && n->is_dir) {
            project_->toggle(*n);
            if (!n->error.empty()) set_status(n->error, true);
        }
    }

    // Enter/щелчок: каталог — раскрыть/свернуть, файл — открыть и перейти в него.
    void sidebar_open(std::size_t row) {
        const ProjectTree::Node* n = sidebar_node(row);
        if (!n) return;
        if (n->is_dir) {
            sidebar_toggle(row);
            return;
        }
        open_file(n->path);
        host_->set_focus(group_->active());
    }

    void focus_sidebar() {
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

    void reveal_in_sidebar() {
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

    // ================================================================ события
    void handle(const platform::Event& ev) {
        using namespace platform;
        if (std::holds_alternative<KeyEvent>(ev) || std::holds_alternative<TextInputEvent>(ev) ||
            std::holds_alternative<MouseButtonEvent>(ev))
            host_->activity();
        // Действия пользователя меняют сессию (правки, курсоры, прокрутка, вкладки) — записать позже.
        if (std::holds_alternative<KeyEvent>(ev) || std::holds_alternative<TextInputEvent>(ev) ||
            std::holds_alternative<MouseButtonEvent>(ev) || std::holds_alternative<WheelEvent>(ev) ||
            std::holds_alternative<DropFileEvent>(ev) || std::holds_alternative<FileDialogEvent>(ev) ||
            std::holds_alternative<TextEditingEvent>(ev))
            touch_session();
        if (std::holds_alternative<CloseRequestEvent>(ev)) {
            request_quit();
        } else if (std::holds_alternative<ResizeEvent>(ev)) {  // размер или масштаб экрана
            if (std::abs(font_px() - fonts_.size_px()) > 0.01F) reload_font();
            layout();
            force_redraw_ = true;
        } else if (std::holds_alternative<ExposeEvent>(ev)) {
            force_redraw_ = true;
        } else if (const auto* f = std::get_if<FocusEvent>(&ev)) {
            on_window_focus(f->gained);
        } else if (const auto* k = std::get_if<KeyEvent>(&ev)) {
            on_key(*k);
        } else if (const auto* t = std::get_if<TextInputEvent>(&ev)) {
            host_->text(t->text);
        } else if (const auto* e = std::get_if<TextEditingEvent>(&ev)) {
            host_->text_editing(*e);
        } else if (const auto* m = std::get_if<MouseButtonEvent>(&ev)) {
            host_->mouse_button(*m);
        } else if (const auto* mm = std::get_if<MouseMoveEvent>(&ev)) {
            host_->mouse_move(*mm);
        } else if (std::holds_alternative<MouseLeaveEvent>(ev)) {
            host_->mouse_leave();
        } else if (const auto* w = std::get_if<WheelEvent>(&ev)) {
            host_->wheel(*w);
        } else if (const auto* d = std::get_if<DropFileEvent>(&ev)) {
            close_overlay();
            const std::filesystem::path path = fs::from_utf8(d->path);
            std::error_code ec;
            std::filesystem::is_directory(path, ec) ? open_folder(path) : open_file(path);
        } else if (const auto* r = std::get_if<FileDialogEvent>(&ev)) {
            on_file_dialog(*r);
        }
    }

    void on_window_focus(bool gained) {
        if (gained) {
            // Фокус возвращается туда, где был; конфиг и файлы могли поправить снаружи.
            host_->set_focus(focus_before_blur_ ? focus_before_blur_ : group_->active());
            focus_before_blur_ = nullptr;
            reload_config(false);
            // Страховка (и единственный способ без наблюдателя): что поменялось, пока нас не было.
            if (project_) project_->refresh();
            index_dirty_ = true;
            for (const auto& b : workspace_.buffers()) check_external_change(*b);
        } else {
            // Без фокуса окна каретка не мигает (процессор спит) и не рисуется.
            focus_before_blur_ = host_->focus();
            host_->set_focus(nullptr);
            for (const auto& b : workspace_.buffers()) b->auto_save().on_window_blur(Clock::now());
        }
        force_redraw_ = true;
    }

    void on_key(const platform::KeyEvent& k) {
        const std::string pending = ui::format_keys(keymap_.pending());
        const ui::Keymap::Match m = keymap_.feed(k, &contexts_);
        switch (m.kind) {
            case ui::Keymap::Match::Kind::kPrefix:
                set_status(std::format("{} was pressed, waiting for the next key...",
                                       ui::display_keys(ui::format_keys(keymap_.pending()))),
                           false);
                break;
            case ui::Keymap::Match::Kind::kCommand:
                if (!pending.empty()) status_.clear();
                execute(m.binding->command, m.binding->args);
                break;
            case ui::Keymap::Match::Kind::kNone:
                if (m.cancelled_sequence)
                    set_status(std::format("{} {} is not a command", ui::display_keys(pending),
                                           ui::display_keys(ui::format_chord({k.key, k.ch, k.mods}))),
                               true);
                break;
        }
    }

    // Выполнить команду реестра; ошибка — в статус-бар.
    void execute(std::string_view name, const json::Object& args = {}) {
        if (auto st = registry_.execute(name, args); !st) set_status(st.error().message, true);
    }

    // --exec: "имя", "имя {json-аргументы}" или "type:текст" (набор текста в элемент с фокусом).
    void run_exec(std::string_view spec) {
        if (spec.starts_with("type:")) {
            host_->text(spec.substr(5));
            return;
        }
        const std::size_t brace = spec.find('{');
        const std::string_view name = spec.substr(0, std::min(brace, spec.find(' ')));
        json::Object args;
        if (brace != std::string_view::npos) {
            auto parsed = json::parse(spec.substr(brace));
            if (!parsed || !parsed->as_object()) {
                set_status(std::format("--exec {}: invalid arguments", name), true);
                return;
            }
            args = *parsed->as_object();
        }
        execute(name, args);
    }

    // ================================================================ команды приложения
    // Имена и заголовки — в ui/app_commands.hpp: по ним проверяются кеймап, меню и палитра.
    static std::string_view app_command_title(std::string_view name) {
#define B3ED_TITLE(id, n, t) \
    if (name == (n)) return std::string_view(t);
        B3ED_APP_COMMANDS(B3ED_TITLE)
#undef B3ED_TITLE
        return {};
    }

    void add_command_with_args(std::string_view name, bool requires_args, commands::Handler fn) {
        const auto st = registry_.add({std::string(name), std::string(app_command_title(name)), requires_args}, std::move(fn));
        B3ED_VERIFY_MSG(st.has_value(), "app command registered twice");
    }

    template <class Fn>
    void add_command(std::string_view name, Fn fn) {
        add_command_with_args(name, false, [fn](const json::Object&) -> Status {
            fn();
            return {};
        });
    }

    void register_app_commands() {
        register_find_commands();
        register_file_commands();
        register_view_commands();
        register_preference_commands();
        register_overlay_commands();
        register_sidebar_commands();
        register_file_ops_commands();
        // Все имена из списка должны получить обработчик (проверка при старте).
#define B3ED_CHECK(id, n, t) B3ED_VERIFY_MSG(registry_.find(n) != nullptr, "app command without a handler: " n);
        B3ED_APP_COMMANDS(B3ED_CHECK)
#undef B3ED_CHECK
    }

    void register_file_commands() {
        add_command("app.new_file", [this] { new_file(); });
        add_command("app.open_file", [this] { show_file_dialog(ui::PathPickerMode::kOpenFile); });
        add_command("app.open_folder", [this] { show_file_dialog(ui::PathPickerMode::kOpenFolder); });
        add_command("app.close_folder", [this] { close_folder(); });
        add_command("app.goto_file", [this] { open_goto_file(""); });
        add_command("app.goto_line", [this] { open_goto_file(":"); });
        add_command("app.revert_file", [this] { revert_file(); });
        add_command("app.set_syntax", [this] { open_set_syntax(); });
        add_command("app.save", [this] { save(); });
        add_command("app.save_as", [this] { save_as(); });
        add_command("app.save_all", [this] { save_all(); });
        add_command("app.toggle_auto_save", [this] { toggle_auto_save(); });
        add_command("app.close_file", [this] {
            if (ui::EditorWidget* e = group_->active()) close_view(*e);
        });
        add_command("app.close_all", [this] { close_all(); });
        add_command("app.reopen_closed_file", [this] {
            if (auto path = workspace_.pop_closed()) {
                open_file(*path);
            } else {
                set_status("No recently closed files", false);
            }
        });
        add_command("app.quit", [this] { request_quit(); });
        // ---- вкладки
        add_command("app.next_file", [this] { group_->cycle(1); });
        add_command("app.previous_file", [this] { group_->cycle(-1); });
        add_command_with_args("app.select_file", true, [this](const json::Object& args) -> Status {
            const json::Value* index = args.find("index");
            if (!index || !index->as_integer() || *index->as_integer() < 0)
                return Error{0, R"(app.select_file: "index" (non-negative integer) is required)"};
            group_->activate_index(static_cast<std::size_t>(*index->as_integer()));  // нет такой — ничего
            return {};
        });
    }

    void register_view_commands() {
        add_command("app.command_palette", [this] { quick_->is_open() ? close_overlay() : open_command_palette(); });
        add_command("app.toggle_sidebar", [this] {
            const bool show = !layout_->sidebar_visible();
            if (!show && host_->focus() == &layout_->sidebar()) host_->set_focus(group_->active());
            layout_->set_sidebar_visible(show);
        });
        add_command("app.focus_sidebar", [this] { focus_sidebar(); });
        add_command("app.refresh_folder", [this] {
            if (project_) project_->refresh();
        });
        add_command("app.reveal_in_sidebar", [this] { reveal_in_sidebar(); });
        add_command("app.split_right", [this] { split_active(ui::SplitDirection::kRight); });
        add_command("app.split_down", [this] { split_active(ui::SplitDirection::kDown); });
        add_command_with_args("app.focus_group", true, [this](const json::Object& args) -> Status {
            if (const auto dir = parse_direction(args)) {
                focus_group(split_->neighbor(*group_, *dir));
                return {};
            }
            const json::Value* index = args.find("index");
            if (!index || !index->as_integer() || *index->as_integer() < 0)
                return Error{0, R"(app.focus_group: "index" (non-negative integer) or "direction" ("left", "right", "up", "down") is required)"};
            const auto groups = split_->groups();
            const auto i = static_cast<std::size_t>(*index->as_integer());
            if (i < groups.size()) focus_group(groups[i]);
            return {};
        });
        add_command_with_args("app.move_file_to_group", true, [this](const json::Object& args) -> Status {
            const auto dir = parse_direction(args);
            if (!dir) return Error{0, R"(app.move_file_to_group: "direction" ("left", "right", "up", "down") is required)"};
            move_view(*dir);
            return {};
        });
        add_command("app.join_groups", [this] { join_groups(); });
        add_command("app.equalize_groups", [this] { split_->equalize(); });
        add_command("app.toggle_menu_bar", [this] { write_setting("menu_bar", json::Value(!settings_->get_bool("menu_bar"))); });
        add_command_with_args("app.open_menu", false, [this](const json::Object& args) -> Status {
            std::size_t index = 0;
            if (const json::Value* id = args.find("id")) {
                const std::string* name = id->as_string();
                const auto it = name ? std::ranges::find(menus_, *name, &ui::MenuItem::id) : menus_.end();
                if (it == menus_.end()) return Error{0, std::format("app.open_menu: no menu {}", json::write(*id, {.indent = 0}))};
                index = static_cast<std::size_t>(it - menus_.begin());
            }
            if (menus_.empty()) return {};
            open_menu(index, true);
            return {};
        });
        add_command("app.zoom_in", [this] { zoom(1); });
        add_command("app.zoom_out", [this] { zoom(-1); });
        add_command("app.zoom_reset", [this] { zoom(0); });
    }

    void register_preference_commands() {
        add_command("app.open_settings", [this] {
            open_config_file(options_.settings_file, "// b3ed settings: see Preferences > Settings — Default.\n{\n}\n");
        });
        add_command("app.open_project_settings", [this] {
            if (!project_) {
                set_status(std::format("No folder open: project settings live in <folder>/.b3ed/settings.json ({})",
                                       key_hint("app.open_folder")),
                           true);
                return;
            }
            open_config_file(project_settings_file(),
                             "// Project settings: override your settings.json for this folder,\n"
                             "// including language sections like \"[cpp]\": { \"tab_size\": 2 }.\n{\n}\n");
        });
        add_command("app.open_default_settings", [this] {
            open_text_view("Default Settings", settings_->schema().default_settings_text());
        });
        add_command("app.open_keybindings", [this] {
            open_config_file(keybindings_file(),
                             "// b3ed key bindings: see Preferences > Key Bindings — Default.\n[\n]\n");
        });
        add_command("app.open_default_keybindings", [this] { open_text_view("Default Key Bindings", ui::default_keybindings_text()); });
        add_command("app.open_menu_file", [this] {
            open_config_file(menu_file(),
                             "// b3ed menu additions: items with an existing \"id\" are appended to that menu.\n"
                             "// [ { \"id\": \"file\", \"children\": [ { \"command\": \"app.close_folder\" } ] } ]\n[\n]\n");
        });
        add_command("app.reload_config", [this] { reload_config(true); });
        add_command("app.about", [this] {
            set_status("b3ed " B3ED_VERSION " — be free editor. GPL-3.0-or-later. No telemetry, no network, no ads.", false);
        });
    }

    void register_overlay_commands() {
        add_command("overlay.select_next", [this] { overlay_move(1); });
        add_command("overlay.select_previous", [this] { overlay_move(-1); });
        add_command("overlay.page_down", [this] { overlay_page(1); });
        add_command("overlay.page_up", [this] { overlay_page(-1); });
        add_command("overlay.accept", [this] { overlay_accept(); });
        add_command("overlay.complete", [this] {
            if (quick_->is_open()) (void)quick_->complete();
        });
        add_command("overlay.cancel", [this] { close_overlay(); });
        add_command("menu.next", [this] { step_menu(1); });
        add_command("menu.previous", [this] { step_menu(-1); });
    }

    // ================================================================ файлы и каталоги
    // Над чем работают команды file.*: строка дерева, если команда пришла из него (фокус в
    // дереве, его контекстное меню, палитра, открытая из дерева), иначе файл активной вкладки.
    std::optional<std::filesystem::path> file_target() const {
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
    std::optional<std::filesystem::path> target_dir() const {
        if (const auto t = file_target()) {
            std::error_code ec;
            return std::filesystem::is_directory(*t, ec) ? *t : t->parent_path();
        }
        if (project_) return project_->root_path();
        return std::nullopt;
    }

    bool is_project_root(const std::filesystem::path& p) const {
        std::error_code ec;
        return project_ && std::filesystem::equivalent(p, project_->root_path(), ec);
    }

    // Запрос имени на быстрой панели: action — операция с файлами (ошибка — панель остаётся
    // открытой с сообщением), then — после закрытия панели (открыть файл, выделить в дереве).
    void prompt_path(std::string name, std::string placeholder, const std::filesystem::path& base, const std::string& initial,
                     std::size_t select_len, std::string verb, std::function<Status(const std::filesystem::path&)> action,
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
            items.push_back({.id = "ok", .label = std::format("{} {}", verb, display_path(*p)),
                             .detail = exists ? "already exists" : ""});
            return items;
        };
        spec.on_accept = [this, base, action = std::move(action), then = std::move(then)](const ui::QuickItem*,
                                                                                         std::string_view query) {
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
        if (select_len > 0) quick_->input().controller().set_selections(SelectionSet(Selection::range(0, select_len)));
    }

    // Дерево — заново (не дожидаясь наблюдателя), путь — раскрыт и выделен.
    void reveal_path(const std::filesystem::path& p) {
        if (!project_) return;
        project_->refresh();
        index_dirty_ = true;
        const ProjectTree::Node* node = project_->reveal(p);
        update_sidebar();
        const auto& rows = project_->rows();
        if (const auto it = std::ranges::find(rows, node); node && it != rows.end())
            layout_->sidebar().select(static_cast<std::size_t>(it - rows.begin()));
    }

    void file_new(bool folder) {
        const auto dir = target_dir();
        if (!dir) {
            if (!folder) new_file();  // ни папки, ни файла: обычный безымянный
            return;
        }
        prompt_path(folder ? "new_folder" : "new_file",
                    folder ? "New folder name (a/b creates both)" : "New file name (sub/dirs/name.txt creates folders)", *dir, "", 0,
                    folder ? "Create folder" : "Create file",
                    [folder](const std::filesystem::path& p) { return folder ? file_ops::create_folder(p) : file_ops::create_file(p); },
                    [this, folder](const std::filesystem::path& p) {
                        reveal_path(p);
                        if (!folder) {
                            open_file(p);
                            host_->set_focus(group_->active());
                        }
                    });
    }

    void file_rename() {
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
        prompt_path("rename", "New name or path (sub/name moves it)", target->parent_path(), name, stem, "Rename to",
                    [this, from = *target](const std::filesystem::path& to) -> Status {
                        if (auto st = file_ops::move(from, to); !st) return st;
                        for (Buffer* b : workspace_.relocate(from, to)) attach_syntax(*b);
                        set_status(std::format("Renamed to {}", display_path(to)), false);
                        return {};
                    },
                    [this](const std::filesystem::path& p) { reveal_path(p); });
    }

    void file_duplicate() {
        const auto target = file_target();
        if (!target || is_project_root(*target)) return;
        const std::string name = fs::to_utf8(file_ops::copy_name(*target).filename());
        std::error_code ec;
        const bool dir = std::filesystem::is_directory(*target, ec);
        const std::size_t stem = dir ? name.size() : fs::to_utf8(std::filesystem::path(fs::from_utf8(name)).stem()).size();
        prompt_path("duplicate", "Name of the copy", target->parent_path(), name, stem, "Copy to",
                    [from = *target](const std::filesystem::path& to) { return file_ops::duplicate(from, to); },
                    [this, dir](const std::filesystem::path& p) {
                        reveal_path(p);
                        if (!dir) open_file(p);
                    });
    }

    // Удаление — только в корзину и после подтверждения; без корзины — отдельный вопрос.
    void file_delete() {
        const auto target = file_target();
        if (!target) return;
        if (is_project_root(*target)) {
            set_status("The project folder itself cannot be deleted from the side bar", true);
            return;
        }
        confirm_delete(*target, false);
    }

    void confirm_delete(const std::filesystem::path& target, bool permanent) {
        ui::QuickPanelSpec spec;
        spec.name = "confirm_delete";
        spec.placeholder = permanent ? "Moving to trash failed — delete permanently?" : "Move to trash?";
        spec.items = [this, target, permanent](std::string_view) {
            std::vector<ui::QuickItem> items;
            items.push_back({.id = "yes",
                             .label = std::format("{} {}", permanent ? "Delete permanently (cannot be undone):" : "Move to Trash:",
                                                  display_path(target))});
            items.push_back({.id = "no", .label = "Cancel"});
            return items;
        };
        spec.on_accept = [this, target, permanent](const ui::QuickItem* item, std::string_view) {
            if (item && item->id == "yes") defer([this, target, permanent] { delete_path(target, permanent); });
            return ui::QuickAccept::kClose;
        };
        show_quick_panel(std::move(spec));
    }

    void delete_path(const std::filesystem::path& target, bool permanent) {
        if (permanent) {
            std::error_code ec;
            std::filesystem::remove_all(target, ec);
            if (ec) {
                set_status(std::format("Cannot delete {}: {}", display_path(target), ec.message()), true);
                return;
            }
        } else if (const Status st = fs::move_to_trash(target); !st) {
            B3ED_WARN("{}", st.error().message);
            confirm_delete(target, true);
            return;
        }
        set_status(std::format("{} {}", permanent ? "Deleted" : "Moved to trash:", display_path(target)), false);
        if (project_) {
            project_->refresh();
            index_dirty_ = true;
        }
        // Открытые файлы остаются (их можно сохранить снова) — с пометкой «удалён на диске».
        for (const auto& b : workspace_.buffers())
            if (b->path() && file_ops::relocated(*b->path(), target, target)) check_external_change(*b);
    }

    void copy_target_path(bool relative) {
        const auto target = file_target();
        if (!target) return;
        std::string text = fs::to_utf8(*target);
        if (relative && project_) {
            const auto rel = target->lexically_relative(project_->root_path());
            if (!rel.empty() && *rel.begin() != "..") text = rel.generic_string();
        }
        clipboard_.set_text(text);
        set_status(std::format("Copied {}", text), false);
    }

    void find_in_folder() {
        const auto dir = target_dir();
        if (!dir) return;
        std::string where = fs::to_utf8(*dir);
        if (project_) {
            const auto rel = dir->lexically_relative(project_->root_path());
            if (!rel.empty() && *rel.begin() != "..") where = rel == "." ? std::string() : rel.generic_string() + "/";
        }
        show_find(ui::FindMode::kFindInFiles);
        layout_->find_panel().set_text(ui::FindPanel::Field::kWhere, where);
    }

    // Строку дерева бросили: каталог под мышью (у файла — его каталог, мимо строк — корень).
    std::optional<std::size_t> tree_drop_row(float x, float y) const {
        if (!project_) return std::nullopt;
        const ui::TreeView& tree = layout_->sidebar();
        if (!tree.contains(x, y)) return std::nullopt;
        const auto& rows = project_->rows();
        const auto row = tree.row_at_point(x, y);
        const ProjectTree::Node* node = row && *row < rows.size() ? rows[*row] : rows.front();
        if (!node->is_dir && node->parent) node = node->parent;
        const auto it = std::ranges::find(rows, node);
        return it != rows.end() ? std::optional(static_cast<std::size_t>(it - rows.begin())) : std::nullopt;
    }

    void drop_tree_row(std::size_t row, std::size_t dir_row) {
        const ProjectTree::Node* from = sidebar_node(row);
        const ProjectTree::Node* dir = sidebar_node(dir_row);
        if (!from || !dir || !from->parent || from->parent == dir) return;  // корень не двигаем; на место — ничего
        const std::filesystem::path src = from->path;
        const std::filesystem::path dst = dir->path / src.filename();
        if (const Status st = file_ops::move(src, dst); !st) {
            set_status(st.error().message, true);
            return;
        }
        for (Buffer* b : workspace_.relocate(src, dst)) attach_syntax(*b);
        set_status(std::format("Moved to {}", display_path(dst)), false);
        touch_session();
        reveal_path(dst);
    }

    void register_file_ops_commands() {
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

    void register_sidebar_commands() {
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
    void sidebar_expand(ui::TreeView& t) {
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
    void sidebar_collapse(ui::TreeView& t) {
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

    // ================================================================ оверлеи
    bool overlay_open() const { return quick_->is_open() || menu_open_.has_value() || context_menu_.has_value(); }

    void close_overlay() {
        if (context_menu_) {
            context_menu_.reset();
            popup_->set_visible(false);
            host_->hide_overlay();
            host_->set_focus(focus_before_menu_ ? focus_before_menu_ : group_->active());
            focus_before_menu_ = nullptr;
        }
        if (menu_open_) {
            menu_open_.reset();
            layout_->menu_bar().set_open(std::nullopt);
            popup_->set_visible(false);
            host_->hide_overlay();
            host_->set_focus(focus_before_menu_ ? focus_before_menu_ : group_->active());
            focus_before_menu_ = nullptr;
        }
        if (quick_->is_open()) {
            quick_->close();
            host_->hide_overlay();
            host_->set_focus(focus_after_quick_ ? focus_after_quick_ : group_->active());
            focus_after_quick_ = nullptr;
        }
    }

    // После закрытия оверлея: выбранная команда/файл (действие отложено, чтобы выполниться
    // на вкладке, а не в поле ввода панели).
    void defer(std::function<void()> action) { after_close_ = std::move(action); }

    void run_deferred() {
        if (auto action = std::exchange(after_close_, nullptr)) action();
    }

    void overlay_move(int delta) {
        if (menu_open_ || context_menu_) {
            popup_->move_selection(delta);
        } else if (quick_->is_open()) {
            quick_->move_selection(delta);
        }
    }

    void overlay_page(int dir) {
        if (quick_->is_open()) quick_->move_page(dir);
    }

    void overlay_accept() {
        if (menu_open_ || context_menu_) {
            activate_menu_item();
            return;
        }
        if (!quick_->is_open()) return;
        if (quick_->accept() == ui::QuickAccept::kClose) {
            close_overlay();
            run_deferred();
        }
    }

    void show_quick_panel(ui::QuickPanelSpec spec) {
        if (menu_open_) close_overlay();
        // Вернуть фокус туда, где был (вкладка или боковая панель).
        if (!quick_->is_open()) focus_after_quick_ = host_->focus();
        quick_->open(std::move(spec));
        quick_->place(host_->root().bounds());
        host_->show_overlay(*quick_, [this](const platform::MouseButtonEvent&) {
            close_overlay();
            return true;
        });
        host_->set_focus(&quick_->input());
    }

    // ---- палитра команд
    void open_command_palette() {
        ui::QuickPanelSpec spec;
        spec.name = "command_palette";
        spec.placeholder = "Type a command";
        spec.empty_text = "No matching commands";
        spec.items = [this](std::string_view query) {
            std::vector<ui::QuickItem> items;
            for (const commands::CommandInfo* info : registry_.all()) {
                const std::string_view n = info->name;
                if (info->requires_args || n.starts_with("overlay.") || n.starts_with("menu.") ||
                    n.starts_with("sidebar.") || n == "app.command_palette" || n == "app.open_menu")
                    continue;
                items.push_back({.id = info->name, .label = info->title.empty() ? info->name : info->title,
                                 .hint = ui::display_keys(keymap_.shortcut_for(info->name).value_or(""))});
            }
            // Недавние — первыми (при пустом запросе), остальные — по заголовку.
            const auto rank = [&](const ui::QuickItem& it) {
                const auto pos = std::ranges::find(recent_commands_, it.id);
                return static_cast<std::size_t>(pos - recent_commands_.begin());
            };
            std::ranges::stable_sort(items, [&](const ui::QuickItem& a, const ui::QuickItem& b) {
                const std::size_t ra = query.empty() ? rank(a) : 0;
                const std::size_t rb = query.empty() ? rank(b) : 0;
                return ra != rb ? ra < rb : a.label < b.label;
            });
            ui::fuzzy_filter(items, query);
            return items;
        };
        spec.on_accept = [this](const ui::QuickItem* item, std::string_view) {
            if (item) {
                std::erase(recent_commands_, item->id);
                recent_commands_.insert(recent_commands_.begin(), item->id);
                if (recent_commands_.size() > kMaxRecentCommands) recent_commands_.resize(kMaxRecentCommands);
                defer([this, name = item->id] { execute(name); });
            }
            return ui::QuickAccept::kClose;
        };
        show_quick_panel(std::move(spec));
    }

    // ================================================================ подсветка синтаксиса
    static constexpr std::size_t kMaxHighlightSize = std::size_t{32} << 20;  // больше — без подсветки

    // Язык буфера для подсветки: выбранный вручную, иначе (если подсветка включена) — по
    // имени файла, первой строке и настройкам.
    std::optional<std::string_view> language_for(const Buffer& b) const {
        if (!syntax_override_.contains(b.id()) && !settings_->get_bool("syntax_highlighting")) return std::nullopt;
        return detect_language(b);
    }

    // Id языка буфера для языковых настроек и контекста ("plain" — без языка); не зависит
    // от того, включена ли подсветка.
    std::string language_id(const Buffer& b) const { return std::string(detect_language(b).value_or("plain")); }

    // Язык (spec) буфера: выбранный вручную или определённый по файлу.
    const syntax::LanguageSpec* language_spec(const Buffer& b) const {
        const auto id = detect_language(b);
        if (!id) return nullptr;
        const auto& specs = syntax::Languages::builtin().specs();
        const auto spec = std::ranges::find(specs, *id, &syntax::LanguageSpec::id);
        return spec != specs.end() ? &*spec : nullptr;
    }

    std::optional<std::string_view> detect_language(const Buffer& b) const {
        if (const auto it = syntax_override_.find(b.id()); it != syntax_override_.end()) {
            if (it->second == "plain") return std::nullopt;
            const auto& specs = syntax::Languages::builtin().specs();
            const auto spec = std::ranges::find(specs, it->second, &syntax::LanguageSpec::id);
            return spec != specs.end() ? std::optional(spec->id) : std::nullopt;
        }
        if (b.scratch()) return std::nullopt;
        std::vector<std::pair<std::string, std::string>> associations;
        if (const json::Object* o = settings_->get("file_associations").as_object())
            for (const auto& [pattern, value] : *o)
                if (const std::string* id = value.as_string()) associations.emplace_back(pattern, *id);
        const TextSnapshot& text = b.document().text();
        const std::string first_line = text.substr(0, std::min<std::size_t>(text.line_end(0), 256));
        const std::filesystem::path name = b.path() ? *b.path() : std::filesystem::path(b.name());
        return syntax::Languages::builtin().detect(name, first_line, associations);
    }

    // Создать/заменить/убрать подсветку буфера и раздать её всем его видам.
    void attach_syntax(Buffer& b) {
        std::optional<std::string_view> id = language_for(b);
        if (b.document().text().size() > kMaxHighlightSize) id.reset();
        const auto it = highlighters_.find(b.id());
        const bool same = it != highlighters_.end() && id && it->second->language().spec().id == *id;
        if (!same) {
            if (it != highlighters_.end()) {
                for (ui::EditorWidget* v : views_of(b)) v->view().set_styler(nullptr);
                highlighters_.erase(it);
            }
            if (id) {
                if (const syntax::Language* lang = syntax::Languages::builtin().get(*id); lang && lang->query()) {
                    auto h = std::make_unique<syntax::Highlighter>(*syntax_, *lang, b.document_ptr());
                    // Обычный файл — сразу в цвете, огромный не ждём; при восстановлении сессии
                    // ждём только видимые вкладки (restore_session).
                    if (syntax_wait_) (void)h->wait_ready(std::chrono::milliseconds(30));
                    highlighters_[b.id()] = std::move(h);
                }
            }
        }
        const auto h = highlighters_.find(b.id());
        for (ui::EditorWidget* v : views_of(b)) v->view().set_styler(h != highlighters_.end() ? h->second.get() : nullptr);
        // Сменился язык (Set Syntax, «Сохранить как» с расширением) — языковые настройки видов.
        std::string language = language_id(b);
        const auto [known, inserted] = languages_.try_emplace(b.id(), language);
        if (!inserted && known->second != language) {
            known->second = std::move(language);
            for (ui::EditorWidget* v : views_of(b))
                v->controller().set_options(editor_options_from_settings(b.document().text(), *settings_, known->second));
        }
    }

    void open_set_syntax() {
        const Buffer* b = active_buffer();
        if (!b) return;
        ui::QuickPanelSpec spec;
        spec.name = "set_syntax";
        spec.placeholder = "Syntax for this file";
        spec.items = [this, id = b->id()](std::string_view query) {
            std::vector<ui::QuickItem> items;
            const auto current = highlighters_.find(id);
            const std::string_view active = current != highlighters_.end() ? current->second->language().spec().id : "plain";
            items.push_back({.id = "plain", .label = "Plain Text", .hint = active == "plain" ? "current" : ""});
            for (const syntax::LanguageSpec& s : syntax::Languages::builtin().specs())
                items.push_back({.id = std::string(s.id), .label = std::string(s.name), .hint = active == s.id ? "current" : ""});
            ui::fuzzy_filter(items, query);
            return items;
        };
        spec.on_accept = [this, id = b->id()](const ui::QuickItem* item, std::string_view) {
            if (item) {
                syntax_override_[id] = item->id;
                if (Buffer* target = workspace_.find(id)) attach_syntax(*target);
            }
            return ui::QuickAccept::kClose;
        };
        show_quick_panel(std::move(spec));
    }

    // ================================================================ поиск в файле
    // Куда ведёт строка вкладки результатов Find in Files.
    struct ResultTarget {
        std::filesystem::path path;
        std::size_t line = 0;
        std::size_t column = 0;
        std::size_t length = 0;
    };

    static constexpr std::size_t kMaxFindMatches = 10000;

    std::optional<ui::FindPanel::Field> find_field() const {
        const ui::FindPanel& p = const_cast<MainLayout*>(layout_)->find_panel();  // NOLINT(cppcoreguidelines-pro-type-const-cast): только чтение
        return p.visible() ? p.field_of(host_->focus()) : std::nullopt;
    }

    // Редактор, в котором ищем: активная вкладка (не поле панели).
    ui::EditorController* find_target() const {
        ui::EditorWidget* w = group_->active();
        return w ? &w->controller() : nullptr;
    }

    void show_find(ui::FindMode mode) {
        ui::FindPanel& panel = layout_->find_panel();
        if (const ui::EditorController* c = find_target()) {
            // Выделение (одна строка) — в поле поиска, как в Sublime/VS Code.
            const Selection& s = c->selections().primary();
            if (!s.empty() && s.length() < 500) {
                const std::string sel = c->document().text().substr(s.start(), s.length());
                if (sel.find('\n') == std::string::npos) panel.set_text(ui::FindPanel::Field::kFind, sel);
            }
            find_anchor_ = s.start();
        }
        if (mode == ui::FindMode::kFindInFiles && panel.text(ui::FindPanel::Field::kWhere).empty() && !project_)
            panel.set_status("No folder open: searching open files", false);
        panel.show(mode);
        layout_->set_find_panel_visible(true);
        ui::EditorWidget& field = panel.field(ui::FindPanel::Field::kFind);
        field.controller().set_selections(SelectionSet(Selection{0, field.controller().document().text().size()}));
        host_->set_focus(&field);
        find_cache_ = {};
        update_find(false);
    }

    void close_find() {
        if (highlighted_editor_) highlighted_editor_->set_highlights({});
        highlighted_editor_ = nullptr;
        find_cache_ = {};
        const bool had_focus = find_field().has_value();
        layout_->set_find_panel_visible(false);
        if (had_focus || !host_->focus()) host_->set_focus(group_->active());
    }

    // Скомпилировать запрос панели (кеш: тот же запрос — та же регулярка). nullptr — ошибка/пусто.
    const Finder* compile_find() {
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
    void update_find(bool move_selection) {
        ui::FindPanel& panel = layout_->find_panel();
        ui::EditorController* target = find_target();
        if (highlighted_editor_ && highlighted_editor_ != target) highlighted_editor_->set_highlights({});
        highlighted_editor_ = target;
        if (!panel.visible() || panel.mode() == ui::FindMode::kFindInFiles || !target) {
            if (target) target->set_highlights({});
            if (panel.mode() == ui::FindMode::kFindInFiles) {
                panel.set_status(project_ ? std::format("in {}", project_->root().name) : "in open files", false);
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
                const auto it = std::ranges::lower_bound(find_matches_, find_anchor_, {}, &TextRange::start);
                const TextRange m = it != find_matches_.end() ? *it : find_matches_.front();
                target->set_selections(SelectionSet(Selection{m.start, m.end}));
                target->reveal_primary();
            }
        }
        update_find_status();
    }

    void update_find_status(std::string_view suffix = {}) {
        ui::FindPanel& panel = layout_->find_panel();
        const ui::EditorController* target = find_target();
        if (find_matches_.empty()) {
            panel.set_status(panel.query().pattern.empty() ? "" : "No results", !panel.query().pattern.empty());
            return;
        }
        const std::string total = std::format("{}{}", find_matches_.size(), find_truncated_ ? "+" : "");
        std::string text = std::format("{} matches", total);
        if (target) {
            const Selection& s = target->selections().primary();
            const auto it = std::ranges::find(find_matches_, TextRange{s.start(), s.end()});
            if (it != find_matches_.end()) text = std::format("{} of {}", (it - find_matches_.begin()) + 1, total);
        }
        panel.set_status(text + std::string(suffix), false);
    }

    // F3 / Enter в панели: следующее (или предыдущее) совпадение, по кругу.
    void find_step(bool forward) {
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
    void find_all() {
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
    void replace_next() {
        ui::EditorController* target = find_target();
        const Finder* finder = target ? compile_find() : nullptr;
        if (!finder) return;
        const TextSnapshot& text = target->document().text();
        const Selection& s = target->selections().primary();
        auto at = finder->find_next(text, s.start(), false);
        if (at && *at == std::optional<TextRange>(TextRange{s.start(), s.end()})) {
            auto plan = finder->plan_replace(text, layout_->find_panel().text(ui::FindPanel::Field::kReplace),
                                              {s.start(), s.end()}, 1);
            if (!plan) {
                set_status(plan.error().message, true);
                return;
            }
            SelectionSet sels(Selection::caret(s.start() + (plan->empty() ? 0 : plan->front().text.size())));
            if (auto st = apply_replacements(*target->document_ptr(), sels, *plan); !st) {
                set_status(st.error().message, true);
                return;
            }
            target->set_selections(sels);
        }
        find_step(true);
    }

    void replace_all() {
        ui::EditorController* target = find_target();
        const Finder* finder = target ? compile_find() : nullptr;
        if (!finder) return;
        const TextSnapshot& text = target->document().text();
        auto plan = finder->plan_replace(text, layout_->find_panel().text(ui::FindPanel::Field::kReplace), {0, text.size()});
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

    void register_find_commands() {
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

    void step_find_field(int direction) {
        ui::FindPanel& panel = layout_->find_panel();
        const auto f = find_field();
        if (!f) return;
        ui::EditorWidget& next = panel.field(panel.neighbour_field(*f, direction));
        next.controller().set_selections(SelectionSet(Selection{0, next.controller().document().text().size()}));
        host_->set_focus(&next);
    }

    // ================================================================ Find in Files
    Buffer& results_buffer() {
        if (Buffer* b = workspace_.find(results_buffer_id_)) return *b;
        Buffer& b = workspace_.new_untitled();
        b.set_display_name("Find Results");
        b.set_scratch(true);
        b.document().set_read_only(true);
        results_buffer_id_ = b.id();
        return b;
    }

    // Изменить текст вкладки результатов (она только для чтения).
    static void write_results(Document& doc, std::size_t offset, std::size_t erase, std::string_view text) {
        doc.set_read_only(false);
        (void)doc.replace(offset, erase, text);
        doc.set_read_only(true);
    }

    void set_results_highlights() {
        if (const Buffer* b = workspace_.find(results_buffer_id_))
            for (ui::EditorWidget* v : views_of(*b)) v->controller().set_highlights(results_highlights_);
    }

    void run_find_in_files() {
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
        search_->start(std::move(*finder), parse_where(where, root, file_filter_from_settings(*settings_)), std::move(open));
        close_find();
        if (const auto views = views_of(rb); !views.empty()) host_->set_focus(views.front());
        set_status("Searching...", false);
    }

    std::string display_path(const std::filesystem::path& p) const {
        if (project_) {
            const auto rel = p.lexically_relative(project_->root_path());
            if (!rel.empty() && *rel.begin() != "..") return rel.generic_string();
        }
        return fs::to_utf8(p);
    }

    // Новые результаты — в конец вкладки (по мере нахождения).
    void drain_project_search() {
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
            add(std::format("\n{} matches in {} files ({} files searched){}\n", stats.hits, stats.files_matched,
                            stats.files_searched, stats.truncated ? " — stopped at the limit" : ""));
            search_done_reported_ = true;
            set_status(std::format("Find in Files: {} matches in {} files", stats.hits, stats.files_matched), false);
        }
        if (text.empty()) return;
        write_results(doc, doc.text().size(), 0, text);
        set_results_highlights();
    }

    // Enter / двойной щелчок в результатах: открыть совпадение под кареткой.
    void goto_result() {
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
    void step_result(int direction) {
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
            for (ui::EditorWidget* v : views_of(*rb)) v->controller().set_selections(SelectionSet(Selection::caret(pos)));
        }
        open_result(it->second);
    }

    void open_result(const ResultTarget& t) {
        open_file(t.path);
        ui::EditorController* c = find_target();
        if (!c) return;
        const TextSnapshot& text = c->document().text();
        const std::size_t start = std::min(text.line_start(t.line) + t.column, text.size());
        c->set_selections(SelectionSet(Selection{start, std::min(start + t.length, text.size())}));
        c->reveal_primary();
        host_->set_focus(group_->active());
    }

    // ---- Ctrl+P: файлы папки и открытые файлы; "имя:строка", ":строка" — строка в текущем
    static constexpr std::size_t kMaxGotoItems = 500;

    // "src/main.cpp:42" → {"src/main.cpp", 42}; без числа после ':' — строка не задана.
    static std::pair<std::string_view, std::optional<std::size_t>> split_line_suffix(std::string_view q) {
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
    std::string display_dir(const std::filesystem::path& file) const {
        const std::filesystem::path dir = file.parent_path();
        if (project_) {
            const std::filesystem::path rel = dir.lexically_relative(project_->root_path());
            if (!rel.empty() && *rel.begin() != "..") return rel == "." ? std::string() : rel.generic_string();
        }
        return fs::to_utf8(dir);
    }

    void open_goto_file(std::string_view initial) {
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
                    if (const Buffer* b = workspace_.find(static_cast<std::uint64_t>(std::stoull(id.substr(1)))))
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

    std::vector<ui::QuickItem> goto_items(std::string_view query) const {
        const auto [name_query, line] = split_line_suffix(query);
        std::vector<ui::QuickItem> items;
        if (name_query.empty() && line) {
            const Buffer* b = active_buffer();
            items.push_back({.id = "", .label = std::format("Go to line {}", *line), .detail = b ? b->name() : ""});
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
                if (std::string dir = display_dir(*b->path()); !dir.empty()) rel = std::move(dir.append(1, '/').append(rel));
            }
            std::string id = b->path() ? fs::to_utf8(*b->path()) : std::format("#{}", b->id());
            if (b->path()) open_paths.insert(id);
            consider({.id = std::move(id), .label = b->name(), .detail = b->path() ? display_dir(*b->path()) : "",
                      .hint = "open"},
                     rel, 2000);
        }
        if (project_) {
            const std::filesystem::path& root = index_->root();
            for (const std::string& rel : index_->files()) {
                if (!name_query.empty() && !fuzzy_may_match(name_query, rel)) continue;  // быстрый отсев
                std::string abs = fs::to_utf8(root / fs::from_utf8(rel));
                if (open_paths.contains(abs)) continue;
                const std::size_t slash = rel.rfind('/');
                ui::QuickItem item{.id = std::move(abs),
                                   .label = slash == std::string::npos ? rel : rel.substr(slash + 1),
                                   .detail = slash == std::string::npos ? std::string() : rel.substr(0, slash)};
                consider(std::move(item), rel, 0);
                if (name_query.empty() && scored.size() >= kMaxGotoItems) break;
            }
        }
        const std::size_t keep = std::min(scored.size(), kMaxGotoItems);
        std::partial_sort(scored.begin(), scored.begin() + static_cast<std::ptrdiff_t>(keep), scored.end(),
                          [](const Scored& a, const Scored& b) {
                              if (a.score != b.score) return a.score > b.score;
                              return a.path_len < b.path_len;  // при равенстве — ближе к корню
                          });
        items.reserve(keep);
        for (std::size_t i = 0; i < keep; ++i) items.push_back(std::move(scored[i].item));
        return items;
    }

    // Перейти к строке (1-based) в активном редакторе.
    void goto_line(std::size_t line) {
        ui::EditorController* c = active_editor();
        if (!c) return;
        const TextSnapshot& text = c->document().text();
        const std::size_t target = std::clamp<std::size_t>(line, 1, text.line_count()) - 1;
        c->set_selections(SelectionSet(Selection::caret(text.line_start(target))));
        c->reveal_primary();
    }

    // ---- внешние изменения файлов (наблюдатель; без него — при возврате фокуса)
    void process_file_changes() {
        auto changes = watcher_->take_changes();
        if (changes.empty()) return;
        std::set<std::filesystem::path> dirs;
        bool overflow = false;
        for (const platform::FileChange& c : changes) {
            if (c.kind == platform::FileChange::Kind::kOverflow) {
                overflow = true;
                continue;
            }
            dirs.insert(c.dir);
            if (const auto file = project_settings_file(); file && c.dir == file->parent_path()) reload_config(false);
            if (c.kind != platform::FileChange::Kind::kModified) index_dirty_ = true;
            if (Buffer* b = workspace_.find(c.dir / fs::from_utf8(c.name))) check_external_change(*b);
        }
        if (overflow) {  // событий было слишком много — перечитать всё
            index_dirty_ = true;
            if (project_) project_->refresh();
            for (const auto& b : workspace_.buffers()) check_external_change(*b);
            return;
        }
        if (project_)
            for (const auto& d : dirs) project_->refresh_directory(d);
    }

    // Файл изменён снаружи: без несохранённых правок — перечитать (как Sublime/VS Code);
    // с правками — ничего не терять: предупредить, автосохранение на паузе.
    void check_external_change(Buffer& b) {
        if (b.deleted_on_disk()) {
            set_status(std::format("{} was deleted on disk; {} saves it again", b.name(), key_hint("app.save")), true);
            return;
        }
        if (!b.changed_on_disk()) return;  // наше собственное сохранение или ничего не изменилось
        if (!b.is_modified()) {
            if (auto st = b.reload(); !st) {
                set_status(st.error().message, true);
            } else {
                set_status(std::format("Reloaded {}: changed on disk", b.name()), false);
            }
            return;
        }
        b.auto_save().on_disk_conflict();
        set_status(std::format("{} changed on disk. Unsaved changes kept: {} reloads it (undo restores), {} overwrites it",
                               b.name(), key_hint("app.revert_file"), key_hint("app.save")),
                   true);
    }

    void revert_file() {
        Buffer* b = active_buffer();
        if (!b || !b->path()) return;
        if (auto st = b->reload(); !st) {
            set_status(st.error().message, true);
            return;
        }
        set_status(std::format("Reverted {} to the file on disk (undo restores your changes)", b->name()), false);
    }

    // Наблюдаем загруженные каталоги дерева и каталоги открытых файлов.
    void update_watches() {
        if (!watcher_->available()) return;
        std::vector<std::filesystem::path> dirs;
        for (const auto& b : workspace_.buffers())
            if (b->path()) dirs.push_back(b->path()->parent_path());
        WatchKey key{project_.get(), project_ ? project_->revision() : 0, dirs};
        if (key == watch_key_) return;
        watch_key_ = std::move(key);
        if (project_)
            for (auto& d : project_->loaded_directories()) dirs.push_back(std::move(d));
        std::ranges::sort(dirs);
        dirs.erase(std::ranges::unique(dirs).begin(), dirs.end());
        for (const auto& w : watcher_->watched())
            if (!std::ranges::binary_search(dirs, w)) watcher_->unwatch(w);
        for (const auto& d : dirs) (void)watcher_->watch(d);
    }

    // ---- файловые диалоги: системный (по настройке) или встроенный
    std::filesystem::path dialog_start_dir() const {
        if (const Buffer* b = active_buffer(); b && b->path()) return b->path()->parent_path();
        if (project_) return project_->root_path();
        std::error_code ec;
        auto cwd = std::filesystem::current_path(ec);
        return ec ? fs::home_dir().value_or("/") : cwd;
    }

    static platform::FileDialogKind native_kind(ui::PathPickerMode mode) {
        switch (mode) {
            case ui::PathPickerMode::kOpenFile: return platform::FileDialogKind::kOpenFile;
            case ui::PathPickerMode::kOpenFolder: return platform::FileDialogKind::kOpenFolder;
            case ui::PathPickerMode::kSaveFile: break;
        }
        return platform::FileDialogKind::kSaveFile;
    }

    // Имя, предлагаемое «Сохранить как»: текущее имя файла или «untitled.txt».
    static std::string suggested_name(ui::PathPickerMode mode, const Buffer* b) {
        if (mode != ui::PathPickerMode::kSaveFile) return {};
        if (b && b->path()) return b->name();
        return "untitled.txt";
    }

    void show_file_dialog(ui::PathPickerMode mode) {
        const Buffer* b = active_buffer();
        const std::string suggested = suggested_name(mode, b);
        const std::filesystem::path start = dialog_start_dir();
        if (settings_->get_string("file_dialogs") == "native" && !native_dialogs_failed_) {
            platform::FileDialogRequest request;
            request.kind = native_kind(mode);
            request.id = ++dialog_id_;
            request.default_location = fs::to_utf8(suggested.empty() ? start : start / fs::from_utf8(suggested));
            request.allow_many = mode == ui::PathPickerMode::kOpenFile;
            pending_dialog_ = PendingDialog{request.id, mode, b ? b->id() : 0};
            platform_->show_file_dialog(*window_, request);
            return;
        }
        show_builtin_dialog(mode, start, suggested, b ? b->id() : 0);
    }

    void show_builtin_dialog(ui::PathPickerMode mode, const std::filesystem::path& start, const std::string& suggested,
                             std::uint64_t buffer_id) {
        show_quick_panel(ui::make_path_picker(
            {.mode = mode, .start_dir = start, .suggested_name = suggested, .filter = file_filter_from_settings(*settings_)},
            [this, mode, buffer_id](std::filesystem::path path) {
                defer([this, mode, buffer_id, path = std::move(path)] { dialog_result(mode, buffer_id, {path}); });
            },
            [this](const std::string& text) { quick_->set_query(text); }));
    }

    void on_file_dialog(const platform::FileDialogEvent& r) {
        if (!pending_dialog_ || pending_dialog_->id != r.id) return;  // устаревший ответ
        const PendingDialog d = pending_dialog_.value();
        pending_dialog_.reset();
        if (!r.error.empty()) {
            // Системного диалога нет (нет портала, zenity) — встроенный, и больше не пробуем.
            B3ED_INFO("native file dialog unavailable ({}), using the built-in one", r.error);
            native_dialogs_failed_ = true;
            show_builtin_dialog(d.mode, dialog_start_dir(), suggested_name(d.mode, workspace_.find(d.buffer_id)),
                                d.buffer_id);
            return;
        }
        std::vector<std::filesystem::path> paths;
        paths.reserve(r.paths.size());
        for (const std::string& p : r.paths) paths.push_back(fs::from_utf8(p));
        if (!paths.empty()) dialog_result(d.mode, d.buffer_id, paths);
    }

    void dialog_result(ui::PathPickerMode mode, std::uint64_t buffer_id, const std::vector<std::filesystem::path>& paths) {
        switch (mode) {
            case ui::PathPickerMode::kOpenFile:
                for (const auto& p : paths) open_file(p);
                break;
            case ui::PathPickerMode::kOpenFolder:
                open_folder(paths.front());
                break;
            case ui::PathPickerMode::kSaveFile: {
                Buffer* b = workspace_.find(buffer_id);
                if (!b) {
                    set_status("The file was closed before saving", true);
                    return;
                }
                if (const Buffer* other = workspace_.find(paths.front()); other && other != b) {
                    set_status(std::format("{} is open in another tab: close it first", other->name()), true);
                    return;
                }
                if (auto st = b->save_as(paths.front()); !st) {
                    set_status(st.error().message, true);
                    return;
                }
                set_status(std::format("Saved {}", b->name()), false);
                break;
            }
        }
    }

    // ---- меню
    void load_menu() {
        std::vector<ui::MenuItem> menus;
        std::vector<std::string> diags;
        if (auto st = ui::load_menu_json(ui::default_menu_text(), "default_menu.json", &registry_, &contexts_, menus, diags); !st)
            diags.push_back(st.error().message);
        for (const auto& d : diags) B3ED_ERROR("{}", d);  // ошибка во встроенном файле — баг сборки
        diags.clear();
        if (const auto file = menu_file()) {
            std::error_code ec;
            if (std::filesystem::exists(*file, ec)) {
                auto text = fs::read_file(*file);
                const Status st = text ? ui::load_menu_json(*text, fs::to_utf8(*file), &registry_, &contexts_, menus, diags)
                                       : Status(text.error());
                if (!st) report_problem(st.error().message);
            }
        }
        for (const auto& d : diags) B3ED_WARN("{}", d);
        if (!diags.empty()) report_problem(diags.front() + (diags.size() > 1 ? std::format(" (+{} more)", diags.size() - 1) : ""));
        if (menu_open_) close_overlay();
        // Меню "context.*" — контекстные (правая кнопка), в полосе меню их нет.
        context_menus_.clear();
        std::erase_if(menus, [&](ui::MenuItem& m) {
            if (!m.id.starts_with("context.")) return false;
            context_menus_.push_back(std::move(m));
            return true;
        });
        menus_ = std::move(menus);
        std::vector<std::string> captions;
        captions.reserve(menus_.size());
        for (const ui::MenuItem& m : menus_) captions.push_back(m.caption);
        layout_->menu_bar().set_captions(std::move(captions));
    }

    // contexts — показать и условные сочетания, действующие сейчас (контекстное меню).
    std::vector<ui::MenuRow> menu_rows(const ui::MenuItem& menu, const ui::ContextProvider* contexts = nullptr) const {
        std::vector<ui::MenuRow> rows;
        for (const ui::MenuItem& item : menu.children) {
            if (item.separator) {
                rows.push_back({.caption = {}, .shortcut = {}, .separator = true});
                continue;
            }
            const commands::CommandInfo* info = registry_.find(item.command);
            std::string caption = item.caption;
            if (caption.empty()) caption = info ? info->title : item.command;
            rows.push_back({.caption = std::move(caption),
                            .shortcut = ui::display_keys(keymap_.shortcut_for(item.command, item.args, contexts).value_or("")),
                            .separator = false,
                            .checkbox = item.is_checkbox,
                            .checked = item.is_checkbox && ui::conditions_hold(item.checkbox, &contexts_)});
        }
        return rows;
    }

    void place_menu_popup() {
        const render::Rect window = host_->root().bounds();
        const ui::MenuBar& bar = layout_->menu_bar();
        // Меню скрыто (Alt+F при выключенной полосе) — выпадает из левого верхнего угла.
        const render::Rect anchor = bar.visible() ? bar.caption_rect(menu_open_.value_or(0)) : render::Rect{0, 0, 0, 0};
        popup_->place(anchor, window);
    }

    void open_menu(std::size_t index, bool select_first) {
        if (index >= menus_.size()) return;
        if (quick_->is_open()) close_overlay();
        if (!menu_open_) {
            focus_before_menu_ = host_->focus();
            host_->set_focus(nullptr);  // набор текста при открытом меню не попадает в редактор
        }
        menu_open_ = index;
        popup_->set_rows(menu_rows(menus_[index]));
        place_menu_popup();
        if (select_first) popup_->select_first();
        layout_->menu_bar().set_open(index);
        popup_->set_visible(true);
        host_->show_overlay(*popup_, [this](const platform::MouseButtonEvent& e) {
            // Щелчок по заголовку открытого меню — просто закрыть; по другому — закрыть
            // и пропустить щелчок (откроется то меню).
            const ui::MenuBar& bar = layout_->menu_bar();
            const bool same = bar.visible() && bar.caption_at(e.x, e.y) == menu_open_;
            close_overlay();
            return same || !bar.visible() || !bar.caption_at(e.x, e.y);
        });
    }

    void step_menu(int delta) {
        if (!menu_open_ || menus_.empty()) return;
        const auto n = static_cast<long long>(menus_.size());
        open_menu(static_cast<std::size_t>((((static_cast<long long>(*menu_open_) + delta) % n) + n) % n), true);
    }

    void activate_menu_item() {
        const ui::MenuItem* menu = nullptr;
        if (menu_open_) menu = &menus_[*menu_open_];
        if (context_menu_) menu = &context_menus_[*context_menu_];
        const auto selected = popup_->selected();
        if (!menu || !selected || *selected >= menu->children.size()) return;
        const ui::MenuItem item = menu->children[*selected];
        close_overlay();
        execute(item.command, item.args);
    }

    // Контекстное меню ("context.<имя>" из меню JSON) у точки окна.
    void open_context_menu(std::string_view id, float x, float y) {
        const auto it = std::ranges::find(context_menus_, id, &ui::MenuItem::id);
        if (it == context_menus_.end() || it->children.empty()) return;
        if (overlay_open()) close_overlay();
        popup_->set_rows(menu_rows(*it, &contexts_));  // пока фокус там, откуда меню вызвали
        focus_before_menu_ = host_->focus();
        host_->set_focus(nullptr);
        context_menu_ = static_cast<std::size_t>(it - context_menus_.begin());
        popup_->place({x, y, 0, 0}, host_->root().bounds());
        popup_->select_first();
        popup_->set_visible(true);
        host_->show_overlay(*popup_, [this](const platform::MouseButtonEvent&) {
            close_overlay();
            return true;
        });
    }

    // ================================================================ цикл
    // После пачки событий: отложенные действия, автосохранение, вкладки, дерево, заголовок, IME.
    void after_events() {
        process_file_changes();
        // Индекс файлов готов — открытая Ctrl+P показывает полный список.
        if (index_->poll() && quick_->is_open() && quick_->name() == "goto_file") {
            quick_->set_empty_text("No matching files");
            quick_->refresh();
        }
        if (std::exchange(pending_overlay_accept_, false)) overlay_accept();  // выбор мышью
        if (std::exchange(pending_goto_result_, false)) goto_result();     // двойной щелчок в результатах
        if (auto drop = std::exchange(pending_tab_drop_, std::nullopt)) drop_tab(*drop->view, drop->target);
        if (auto at = std::exchange(pending_context_menu_, std::nullopt)) open_context_menu("context.sidebar", at->first, at->second);
        if (auto drop = std::exchange(pending_tree_drop_, std::nullopt)) drop_tree_row(drop->first, drop->second);
        if (session_) {
            if (auto error = session_->take_error()) set_status("Session not saved: " + *error, true);
        }
        drain_project_search();
        for (auto& [id, h] : highlighters_) (void)h->poll();  // готовый разбор → перерисовка через ревизию
        if (layout_->find_panel().visible()) update_find(false);  // правки, другая вкладка — подсветка заново
        // Вкладка потеряла фокус (палитра, другая вкладка, окно) — повод для on_focus_change.
        auto* focused_view = dynamic_cast<ui::EditorWidget*>(host_->focus());
        if (!buffer_of(focused_view)) focused_view = nullptr;  // поле ввода панели — не вкладка
        if (ui::EditorGroup* g = group_of(focused_view)) group_ = g;  // щелчок в другой сплит
        if (last_focused_view_ && last_focused_view_ != focused_view) {
            if (Buffer* b = buffer_of(last_focused_view_)) b->auto_save().on_editor_blur(Clock::now());
        }
        last_focused_view_ = focused_view;
        // Таймеры — после каждой пачки событий: пока мышь двигается (автопрокрутка),
        // таймаут ожидания может вообще не наступать.
        on_timers();

        // ● изменённых, имена после сохранения; акцент — у группы с фокусом (сравнение — внутри).
        for (ui::EditorGroup* g : split_->groups()) {
            g->refresh_tabs();
            g->tab_bar().set_focused_group(g == group_);
        }
        update_sidebar();
        update_watches();
        update_title();
        const ui::EditorController* active = active_editor();
        if (auto* w = dynamic_cast<ui::EditorWidget*>(host_->focus())) {
            const render::Rect c = w->caret_rect();
            window_->set_text_input_area(static_cast<int>(c.x), static_cast<int>(c.y), static_cast<int>(c.w),
                                         static_cast<int>(c.h));
        }
        // Выделенный текст становится «первичным выделением» (поведение X11).
        if (!active) return;
        const Selection& p = active->selections().primary();
        if (!p.empty() && p.length() <= kMaxPrimarySelection && (p != last_primary_ || active != last_primary_owner_)) {
            clipboard_.set_primary_text(active->document().text().substr(p.start(), p.length()));
            last_primary_ = p;
            last_primary_owner_ = active;
        }
    }

    // ---- таймеры: виджеты (мигание, автопрокрутка), автосохранение, подтверждения
    std::optional<std::chrono::milliseconds> next_timeout() const {
        std::optional<Clock::time_point> at = host_->next_tick();
        const auto earliest = [&](std::optional<Clock::time_point> t) {
            if (t && (!at || *t < *at)) at = t;
        };
        earliest(workspace_.next_auto_save());
        earliest(session_due_);
        if (confirm_) earliest(confirm_->at + kConfirmWindow);
        if (!at) return std::nullopt;  // спим до события
        const auto now = Clock::now();
        if (*at <= now) return 0ms;
        return std::chrono::ceil<std::chrono::milliseconds>(*at - now);
    }

    void on_timers() {
        const auto now = Clock::now();
        host_->tick(now);
        for (const auto& b : workspace_.buffers())
            if (b->auto_save().due(now)) report_auto_save(b->auto_save_now(now, composing(*b)));
        if (session_due_ && now >= *session_due_) {
            session_due_.reset();
            session_->submit(capture_session());
        }
        if (confirm_ && now - confirm_->at > kConfirmWindow) {
            confirm_.reset();
            status_.clear();
            force_redraw_ = true;
        }
    }

    bool needs_redraw() const { return force_redraw_ || host_->revision() != drawn_revision_; }

    // ================================================================ автосохранение
    void configure_auto_save() {
        const auto mode = AutoSave::parse_mode(settings_->get_string("auto_save")).value_or(AutoSave::Mode::kOff);
        workspace_.configure_auto_save(mode, std::chrono::milliseconds(settings_->get_int("auto_save_delay")));
        force_redraw_ = true;  // индикатор в строке состояния
    }

    // Успешное автосохранение молчит; конфликт и ошибка — одно сообщение.
    void report_auto_save(const Buffer::AutoSaveOutcome& outcome) {
        if (!outcome.message.empty()) set_status(outcome.message, true);
    }

    // Записать настройку в settings.json (сохраняя комментарии) и применить. false — ошибка.
    bool write_setting(std::string_view key, const json::Value& value) {
        if (options_.settings_file) {
            if (auto st = config::write_user_setting(*options_.settings_file, key, value); !st) {
                set_status(st.error().message, true);
                return false;
            }
            reload_config(true);
        } else if (auto st = settings_->set(config::Layer::kUser, key, value); !st) {
            set_status(st.error().message, true);
            return false;
        }
        return true;
    }

    void toggle_auto_save() {
        const bool enable = workspace_.auto_save_mode() == AutoSave::Mode::kOff;
        if (!write_setting("auto_save", json::Value(enable ? "after_delay" : "off"))) return;
        if ((workspace_.auto_save_mode() != AutoSave::Mode::kOff) != enable) {  // перекрыто, например, командной строкой
            set_status("Auto Save: the setting is overridden", true);
            return;
        }
        set_status(enable ? std::format("Auto Save on: {} ms after the last edit", settings_->get_int("auto_save_delay"))
                          : std::string("Auto Save off"),
                   false);
    }

    // ================================================================ настройки
    float font_px() const {
        const auto base = static_cast<float>(settings_->get_number("font_size"));
        return std::max(4.0F, base + zoom_) * window_->display_scale();
    }

    // Применить изменившиеся настройки на лету.
    void apply_settings(const std::vector<std::string>& keys) {
        const auto changed = [&](std::string_view k) { return std::ranges::find(keys, k) != keys.end(); };
        if (changed("font_face") || changed("font_size")) {
            reload_font();
            layout();
        }
        if (changed("text_contrast")) renderer_->set_text_contrast(static_cast<float>(settings_->get_number("text_contrast")));
        if (changed("auto_save") || changed("auto_save_delay")) configure_auto_save();
        if (changed("syntax_highlighting") || changed("file_associations"))
            for (const auto& b : workspace_.buffers()) attach_syntax(*b);
        if (changed("menu_bar")) layout_->set_menu_bar_visible(settings_->get_bool("menu_bar"));
        if (changed("sidebar_width"))
            layout_->set_sidebar_width(static_cast<float>(settings_->get_int("sidebar_width")) * window_->display_scale());
        if (project_ && (changed("folder_exclude_patterns") || changed("file_exclude_patterns"))) {
            project_->set_filter(file_filter_from_settings(*settings_));
            index_dirty_ = true;
        }
        for (ui::EditorWidget* e : all_views()) {
            if (changed("caret_blink")) e->set_caret_blink(settings_->get_bool("caret_blink"));
            ui::EditorController& c = e->controller();
            const Buffer* b = buffer_of(e);
            c.set_options(editor_options_from_settings(c.document().text(), *settings_, b ? language_id(*b) : "plain"));
        }
        force_redraw_ = true;
    }

    std::optional<std::filesystem::path> config_file(std::string_view name) const {
        if (!options_.settings_file) return std::nullopt;
        return options_.settings_file->parent_path() / name;
    }
    std::optional<std::filesystem::path> keybindings_file() const { return config_file("keybindings.json"); }
    std::optional<std::filesystem::path> menu_file() const { return config_file("menu.json"); }

    // Открыть пользовательский конфиг во вкладке (нет файла — создать с подсказкой).
    void open_config_file(const std::optional<std::filesystem::path>& file, std::string_view template_text) {
        if (!file) {
            set_status("No configuration directory (HOME / APPDATA is not set)", true);
            return;
        }
        std::error_code ec;
        if (!std::filesystem::exists(*file, ec)) {
            std::filesystem::create_directories(file->parent_path(), ec);
            if (auto st = fs::write_file_atomic(*file, template_text); !st) {
                set_status(st.error().message, true);
                return;
            }
        }
        open_file(*file);
    }

    // Справочный текст (настройки и клавиши по умолчанию) — безымянной вкладкой.
    void open_text_view(std::string name, std::string_view text) {
        for (const auto& b : workspace_.buffers()) {
            if (!b->path() && b->name() == name) {  // уже открыт — переключиться
                activate_existing_view(*b);
                return;
            }
        }
        Buffer& b = workspace_.new_untitled(text);
        b.set_display_name(std::move(name));
        open_view(b);
    }

    // Встроенный кеймап + пользовательский keybindings.json поверх.
    void load_keymap() {
        std::vector<std::string> diags;
        ui::Keymap k = ui::default_keymap(&registry_, &diags, &contexts_);
        for (const auto& d : diags) B3ED_ERROR("{}", d);  // ошибка во встроенном файле — баг сборки
        diags.clear();
        if (const auto file = keybindings_file()) {
            keymap_mtime_ = fs::modification_time(*file);
            std::error_code ec;
            if (std::filesystem::exists(*file, ec)) {
                auto text = fs::read_file(*file);
                const Status st =
                    text ? k.load_json(*text, fs::to_utf8(*file), &registry_, diags, &contexts_) : Status(text.error());
                if (!st) {
                    // Синтаксическая ошибка: оставляем прежний кеймап целиком.
                    report_problem(st.error().message);
                    return;
                }
            }
        }
        keymap_ = std::move(k);
        for (const auto& d : diags) B3ED_WARN("{}", d);
        if (!diags.empty()) report_problem(diags.front() + (diags.size() > 1 ? std::format(" (+{} more)", diags.size() - 1) : ""));
        // Подсказка пустого окна — с актуальными сочетаниями.
        std::vector<std::string> hint;
        for (const std::string_view cmd : {"app.new_file", "app.open_file", "app.open_folder", "app.command_palette"}) {
            const commands::CommandInfo* info = registry_.find(cmd);
            if (const auto keys = keymap_.shortcut_for(cmd); info && keys)
                hint.push_back(std::format("{}   {}", info->title, ui::display_keys(*keys)));
        }
        empty_hint_ = std::move(hint);
        for (ui::EditorGroup* g : split_->groups()) g->set_empty_hint(empty_hint_);
        sidebar_key_ = {};  // подсказка дерева тоже показывает сочетание
    }

    // Перечитать settings.json, keybindings.json и menu.json (force — без проверки времени изменения).
    void reload_config(bool force) {
        if (options_.settings_file) {
            const auto mtime = fs::modification_time(*options_.settings_file);
            if (force || mtime != settings_mtime_) {
                settings_mtime_ = mtime;
                report_settings_load(settings_->load_user_file(*options_.settings_file));
            }
        }
        if (const auto file = keybindings_file()) {
            if (force || fs::modification_time(*file) != keymap_mtime_) load_keymap();
        }
        if (const auto file = menu_file()) {
            const auto mtime = fs::modification_time(*file);
            if (force || mtime != menu_mtime_) {
                menu_mtime_ = mtime;
                load_menu();
            }
        }
        if (const auto file = project_settings_file()) {
            const auto mtime = fs::modification_time(*file);
            if (force || mtime != project_settings_mtime_) {
                project_settings_mtime_ = mtime;
                report_settings_load(settings_->load_file(config::Layer::kProject, *file));
            }
        }
    }

    void report_problem(const std::string& message) {
        B3ED_WARN("{}", message);
        set_status(message, true);
    }

    void report_settings_load(const Status& st) {
        if (!st) {
            report_problem(st.error().message);
            return;
        }
        const auto diags = settings_->diagnostics();
        for (const auto& d : diags) B3ED_WARN("{}", d);
        if (!diags.empty()) set_status(diags.front() + (diags.size() > 1 ? std::format(" (+{} more)", diags.size() - 1) : ""), true);
    }

    // ================================================================ сохранение, выход, масштаб
    void save() {
        Buffer* b = active_buffer();
        if (!b) return;
        if (!b->path()) {  // безымянный — спросить имя
            show_file_dialog(ui::PathPickerMode::kSaveFile);
            return;
        }
        // Явное сохранение — решение пользователя: перезаписывает и изменённый на диске файл.
        if (auto st = b->save(); !st) {
            set_status(st.error().message, true);
            return;
        }
        set_status(std::format("Saved {}", b->name()), false);
    }

    void save_as() {
        if (active_buffer()) show_file_dialog(ui::PathPickerMode::kSaveFile);
    }

    void save_all() {
        std::size_t saved = 0;
        std::size_t untitled = 0;
        for (const auto& b : workspace_.buffers()) {
            if (!b->is_modified()) continue;
            if (!b->path()) {
                ++untitled;
                continue;
            }
            if (auto st = b->save(); !st) {
                set_status(st.error().message, true);
                return;
            }
            ++saved;
        }
        set_status(untitled ? std::format("Saved {} files; {} untitled — use {} in their tabs", saved, untitled,
                                          key_hint("app.save_as"))
                            : std::format("Saved {} files", saved),
                   untitled != 0);
    }

    void request_quit() {
        std::vector<Buffer*> all;
        for (const auto& b : workspace_.buffers()) all.push_back(b.get());
        if (session_ && settings_->get_bool("hot_exit")) {
            // Hot exit: несохранённое уходит в сессию, спрашивать не о чем. Автосохранение —
            // как обычно при выходе (файл на диске совпадёт с тем, что видел пользователь).
            save_before_leaving();
            const Status st = session_->save_now(capture_session());
            if (st) {
                remember_last_session();
                quit_ = true;
                return;
            }
            // Не записали — правки не теряем молча: обычный вопрос о несохранённом.
            report_problem(std::format("Cannot save the session: {}", st.error().message));
        }
        if (!may_discard(all, "quit", "app.quit")) return;
        if (session_) {
            if (const Status st = session_->save_now(capture_session()); !st) B3ED_WARN("session not saved: {}", st.error().message);
            remember_last_session();
        }
        quit_ = true;
    }

    // Запуск без аргументов откроет сессию окна, закрытого последним.
    void remember_last_session() {
        if (const auto state = fs::state_dir())
            if (const Status st = write_last_session(*state, session_folder_); !st) B3ED_WARN("{}", st.error().message);
    }

    // ================================================================ сессия
    // Сессия у каждой папки своя (и одна — у окна без папки); ведёт её одно окно.
    // При запуске — сессия папки из аргументов, иначе последняя.
    void start_session(const std::optional<std::filesystem::path>& folder_arg) {
        const auto state = fs::state_dir();
        if (!state) return;
        migrate_legacy_session(*state);
        std::optional<std::filesystem::path> folder = folder_arg;
        if (!folder_arg) {
            if (auto last = read_last_session(*state)) folder = std::move(*last);
        }
        auto lock = lock_session(*state, folder);
        if (!lock) {
            if (lock.error().code == fs::FileLock::kLockBusy) {
                B3ED_INFO("the session of this folder is open in another b3ed window: this one runs without it");
            } else {
                B3ED_WARN("session disabled: {}", lock.error().message);
            }
            return;
        }
        attach_session(*state, folder, std::move(*lock));
        restore_session();
        std::error_code ec;
        if (folder && !project_ && std::filesystem::is_directory(*folder, ec)) set_project(*folder);
    }

    static Result<fs::FileLock> lock_session(const std::filesystem::path& state, const std::optional<std::filesystem::path>& folder) {
        const std::filesystem::path dir = session_dir(state, folder);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return fs::FileLock::try_lock(dir / "session.lock");
    }

    void attach_session(const std::filesystem::path& state, const std::optional<std::filesystem::path>& folder,
                        fs::FileLock lock) {
        session_.reset();  // прежний писатель дописывает своё — и только потом отпускаем его блокировку
        session_lock_.emplace(std::move(lock));
        session_ = std::make_unique<SessionWriter>(session_dir(state, folder), [p = platform_] { p->wake(); });
        session_folder_ = folder;
        session_due_.reset();
        // Ключи текстов этого запуска не пересекаются с ключами прошлых.
        session_instance_ = std::format("{:x}", std::chrono::system_clock::now().time_since_epoch().count());
        if (const Status st = write_last_session(state, folder); !st) B3ED_WARN("{}", st.error().message);
    }

    // Открыли другую папку (или закрыли папку): текущее уходит в свою сессию (с несохранённым —
    // hot exit), окно восстанавливает сессию новой папки, как его оставили.
    void switch_session(const std::optional<std::filesystem::path>& folder) {
        const auto state = fs::state_dir();
        if (!state || !session_) return;
        const bool hot = settings_->get_bool("hot_exit");
        save_before_leaving();
        if (!hot && workspace_.modified_count() > 0) {
            set_status(std::format("Save or close unsaved files before {} (hot_exit is off)",
                                   folder ? "opening another folder" : "closing the folder"),
                       true);
            return;
        }
        auto lock = lock_session(*state, folder);
        if (!lock) {
            set_status(lock.error().code == fs::FileLock::kLockBusy
                           ? std::format("{} is open in another b3ed window",
                                         folder ? fs::to_utf8(folder->filename()) : std::string("A window without a folder"))
                           : lock.error().message,
                       true);
            return;
        }
        if (const Status st = session_->save_now(capture_session()); !st) {
            report_problem(std::format("Cannot save the session: {}", st.error().message));
            return;
        }
        // Всё текущее уже в сессии: закрываем без вопросов.
        if (quick_->is_open() || menu_open_) close_overlay();
        if (layout_->find_panel().visible()) close_find();
        for (ui::EditorWidget* v : all_views()) close_view(*v, true);
        clear_project();
        workspace_.set_closed({});
        attach_session(*state, folder, std::move(*lock));
        restore_session();
        std::error_code ec;
        if (folder && !project_ && std::filesystem::is_directory(*folder, ec)) set_project(*folder);
        if (!folder) layout_->set_sidebar_visible(false);
        host_->set_focus(group_->active());
    }

    // Автосохранение при уходе (выход, другая папка): файл на диске — как видел пользователь.
    void save_before_leaving() {
        for (const auto& b : workspace_.buffers())
            if (b->is_modified() && b->auto_save().enabled() && b->path() && !b->auto_save().conflict())
                report_auto_save(b->auto_save_now(Clock::now(), composing(*b)));
    }

    void touch_session() {
        if (session_ && !session_due_) session_due_ = Clock::now() + kSessionSaveDelay;
    }

    // Состояние окна для сессии (тексты — снапшоты, O(1)).
    Session capture_session() const {
        const bool hot = settings_->get_bool("hot_exit");
        const bool remember = settings_->get_bool("remember_open_files");
        Session s;
        if (remember && project_) s.folder = project_->root_path();
        s.sidebar_visible = remember && layout_->sidebar_visible();
        s.sidebar_width = layout_->sidebar_width() / window_->display_scale();
        std::unordered_map<const Buffer*, std::size_t> index;
        for (const auto& b : workspace_.buffers()) {
            const bool unsaved = hot && b->is_modified();
            // Служебные и справочные вкладки, приветствие — не восстанавливаются.
            const bool reference = !b->path() && !b->document().text().empty();
            if (b->scratch() || (!unsaved && (!remember || reference))) continue;
            SessionBuffer sb{.path = b->path()};
            if (const auto it = syntax_override_.find(b->id()); it != syntax_override_.end()) sb.syntax = it->second;
            if (unsaved) {
                const Document& doc = b->document();
                sb.unsaved = SessionText{.key = std::format("{}-{}-{}", session_instance_, b->id(), doc.version()),
                                         .text = doc.snapshot(),
                                         .line_ending = doc.line_ending(),
                                         .encoding = doc.encoding(),
                                         .bom = doc.has_bom(),
                                         .disk_mtime = mtime_ticks(b->disk_mtime())};
            }
            index[b.get()] = s.buffers.size();
            s.buffers.push_back(std::move(sb));
        }
        const auto groups = split_->groups();
        for (std::size_t gi = 0; gi < groups.size(); ++gi) {
            const ui::EditorGroup* g = groups[gi];
            SessionGroup sg;
            for (const ui::EditorWidget* v : g->editors()) {
                const auto it = index.find(buffer_of(v));
                if (it == index.end()) continue;
                if (v == g->active()) sg.active = sg.views.size();
                const ui::EditorController& c = v->controller();
                const SelectionSet& sels = c.selections();
                sg.views.push_back({.buffer = it->second,
                                    .selections = {sels.begin(), sels.end()},
                                    .primary = sels.primary_index(),
                                    .scroll_row = c.scroll_y() / measurer_.line_height(),
                                    .scroll_column = c.scroll_x() / measurer_.cell_width()});
            }
            if (g == group_) s.active_group = gi;
            s.groups.push_back(std::move(sg));
        }
        s.layout = to_session_layout(split_->shape());
        if (remember) s.recently_closed = workspace_.closed();
        prune_session(s);
        return s;
    }

    void restore_session() {
        std::vector<std::string> warnings;
        auto loaded = session_->load(warnings);
        for (const auto& w : warnings) B3ED_WARN("{}", w);
        if (!loaded) {
            report_problem(std::format("Session not restored: {}", loaded.error().message));
            return;
        }
        if (!*loaded) return;
        const Session& s = **loaded;
        if (s.folder) {
            std::error_code ec;
            if (std::filesystem::is_directory(*s.folder, ec)) set_project(*s.folder);
        }
        if (s.sidebar_width > 0) layout_->set_sidebar_width(static_cast<float>(s.sidebar_width) * window_->display_scale());
        layout_->set_sidebar_visible(s.sidebar_visible);

        std::vector<std::string> changed;
        std::vector<Buffer*> buffers;
        buffers.reserve(s.buffers.size());
        for (const SessionBuffer& sb : s.buffers) buffers.push_back(restore_buffer(sb, changed, warnings));

        syntax_wait_ = false;  // подсветку ждём только у видимых вкладок (ниже)
        const std::vector<ui::EditorGroup*> groups = split_->set_shape(to_split_shape(s.layout));
        for (std::size_t gi = 0; gi < groups.size() && gi < s.groups.size(); ++gi) {
            group_ = groups[gi];
            ui::EditorWidget* active = nullptr;
            const SessionGroup& sg = s.groups[gi];
            for (std::size_t vi = 0; vi < sg.views.size(); ++vi) {
                const SessionView& sv = sg.views[vi];
                Buffer* b = buffers[sv.buffer];
                if (!b) continue;
                ui::EditorWidget& view = open_view(*b, group_->editors().size());
                ui::EditorController& c = view.controller();
                if (!sv.selections.empty()) {
                    SelectionSet sels(sv.selections, sv.primary);
                    sels.clamp(c.document().text().size());
                    c.set_selections(sels);
                }
                c.scroll_to(static_cast<float>(sv.scroll_column) * measurer_.cell_width(),
                            static_cast<float>(sv.scroll_row) * measurer_.line_height());
                if (vi == sg.active || !active) active = &view;
            }
            if (active) groups[gi]->activate(*active);
        }
        syntax_wait_ = true;
        for (const ui::EditorGroup* g : groups) {
            if (const Buffer* b = buffer_of(g->active())) {
                if (const auto it = highlighters_.find(b->id()); it != highlighters_.end())
                    (void)it->second->wait_ready(std::chrono::milliseconds(30));
            }
        }
        // Группы, чьи файлы не открылись, закрываются (последняя остаётся).
        for (ui::EditorGroup* g : split_->groups())
            if (g->empty() && split_->groups().size() > 1) split_->remove(*g);
        const auto now_groups = split_->groups();
        group_ = s.active_group < groups.size() && std::ranges::find(now_groups, groups[s.active_group]) != now_groups.end()
                     ? groups[s.active_group]
                     : now_groups.front();
        workspace_.set_closed(s.recently_closed);

        if (!changed.empty()) {
            set_status(std::format("{} changed on disk since the last session. Unsaved changes kept: {} reloads it "
                                   "(undo restores), {} overwrites it",
                                   changed.size() == 1 ? changed.front() : std::format("{} files", changed.size()),
                                   key_hint("app.revert_file"), key_hint("app.save")),
                       true);
        } else if (!warnings.empty()) {
            report_problem(warnings.front() + (warnings.size() > 1 ? std::format(" (+{} more)", warnings.size() - 1) : ""));
        }
    }

    // Буфер из сессии: файл — с диска, несохранённое — правкой поверх. nullptr — не открылся.
    Buffer* restore_buffer(const SessionBuffer& sb, std::vector<std::string>& changed, std::vector<std::string>& warnings) {
        Buffer* b = nullptr;
        if (sb.path) {
            std::error_code ec;
            if (!sb.unsaved && !std::filesystem::exists(*sb.path, ec)) return nullptr;  // удалён — вкладку не воскрешаем
            auto opened = workspace_.open(*sb.path);
            if (!opened) {
                warnings.push_back(opened.error().message);
                return nullptr;
            }
            b = opened->buffer;
        } else {
            b = &workspace_.new_untitled();
        }
        if (!sb.syntax.empty()) syntax_override_[b->id()] = sb.syntax;
        if (const auto& u = sb.unsaved) {
            if (const Status st = b->restore_unsaved(u->text.text(), u->line_ending, u->encoding, u->bom); !st) {
                warnings.push_back(std::format("{}: {}", b->name(), st.error().message));
            } else if (b->path() && b->is_modified() && mtime_ticks(fs::modification_time(*b->path())) != u->disk_mtime) {
                // Файл изменили, пока редактор был закрыт: правки сохраняем, перезапись — только явно.
                b->auto_save().on_disk_conflict();
                changed.push_back(b->name());
            }
        }
        return b;
    }

    void zoom(int dir) {
        // Масштаб — временная поправка поверх font_size (настройку не переписывает).
        zoom_ = dir == 0 ? 0.0F : std::clamp(zoom_ + static_cast<float>(dir), -10.0F, 60.0F);
        reload_font();
        layout();
        if (ui::EditorController* c = active_editor()) c->reveal_primary();
    }

    void reload_font() {
        auto fonts = render::FontSet::load(settings_->get_string("font_face"), font_px());
        if (!fonts) {
            set_status(fonts.error().message, true);
            return;
        }
        fonts_ = std::move(*fonts);
        measurer_.set_fonts(fonts_);
        // Ширина символов изменилась — перенос и пределы прокрутки тоже.
        for (ui::EditorWidget* e : all_views()) e->controller().invalidate_layout();
        quick_->input().controller().invalidate_layout();
        layout_->menu_bar().layout();
        force_redraw_ = true;
    }

    void set_status(std::string text, bool error) {
        status_ = std::move(text);
        status_error_ = error;
        force_redraw_ = true;
    }

    void update_title() {
        const Buffer* b = active_buffer();
        std::string title;
        if (b) title = std::format("{}{} — ", b->is_modified() ? "● " : "", b->name());
        if (project_) title += project_->root().name + " — ";
        title += "b3ed";
        if (title != title_) {
            title_ = std::move(title);
            window_->set_title(title_);
        }
    }

    // ================================================================ отрисовка
    void update_status_bar() {
        ui::EditorWidget* view = group_->active();
        const ui::EditorController* active = active_editor();
        // Ошибка редактора (например, «нечего вставлять») важнее общего сообщения.
        const bool editor_error = active && !active->last_error().empty();
        const std::string message = for_status_bar(editor_error ? active->last_error() : status_);
        const bool error = editor_error || status_error_;
        if (!view) {
            layout_->status_bar().set("", message, "", error);
            return;
        }
        ui::EditorController& c = view->controller();
        const Document& doc = c.document();
        const TextSnapshot& text = doc.text();
        const Selection& p = c.selections().primary();
        const std::size_t line = text.line_of_offset(p.head);
        // Колонка — визуальная (табы раскрыты), как в Sublime/VS Code.
        const std::string before = text.substr(text.line_start(line), p.head - text.line_start(line));
        const auto col = static_cast<std::size_t>(std::lround(c.measurer().layout(before).width / measurer_.cell_width())) + 1;
        const IndentStyle& indent = c.options().indent;

        std::string left = std::format("Ln {}, Col {}", line + 1, col);
        if (c.selections().size() > 1) left += std::format("   {} cursors", c.selections().size());
        // Выделено — в символах (кодовых точках), а не в байтах UTF-8; большие — не считаем.
        if (!p.empty())
            left += p.length() <= (std::size_t{1} << 20)
                        ? std::format("   ({} selected)", utf8::length(text.substr(p.start(), p.length())))
                        : std::format("   ({} bytes selected)", p.length());
        std::string auto_save;
        if (const Buffer* b = buffer_of(view); b && b->auto_save().enabled())
            auto_save = b->auto_save().conflict() ? "Auto Save: paused   " : "Auto Save   ";
        std::string language = "Plain Text";
        if (const Buffer* b = buffer_of(view)) {
            if (const auto it = highlighters_.find(b->id()); it != highlighters_.end())
                language = std::string(it->second->language().spec().name);
        }
        std::string right = std::format("{}{}{} {}   {}{}   {}   {}   {:.1f} ms", auto_save,
                                        c.word_wrap_active() ? "Wrap   " : "", indent.use_tabs ? "Tabs:" : "Spaces:",
                                        indent.width, to_string(doc.encoding()), doc.has_bom() ? " BOM" : "",
                                        to_string(doc.line_ending()), language, frame_ms_);
        layout_->status_bar().set(std::move(left), message, std::move(right), error);
    }

    void draw() {
        const auto t0 = Clock::now();
        update_status_bar();
        renderer_->begin_frame(window_->pixel_width(), window_->pixel_height(), theme_.background);
        ui::PaintContext ctx{.renderer = *renderer_, .glyphs = glyphs_, .measurer = measurer_, .theme = theme_, .now = t0};
        host_->paint(ctx);
        renderer_->end_frame();
        drawn_revision_ = host_->revision();
        force_redraw_ = false;
        frame_ms_ = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    }

    // Для статус-бара пути внутри каталога конфигурации сокращаются до имени файла
    // ("settings.json: ...", "keybindings.json: ..."); в логе — полные пути.
    std::string for_status_bar(std::string msg) const {
        if (options_.settings_file) {
            std::string dir = fs::to_utf8(options_.settings_file->parent_path());
            dir.push_back(static_cast<char>(std::filesystem::path::preferred_separator));
            for (std::size_t pos = msg.find(dir); pos != std::string::npos; pos = msg.find(dir, pos)) msg.erase(pos, dir.size());
        }
        return msg;
    }

    int save_screenshot(const std::filesystem::path& path) const {
        const auto px = renderer_->read_pixels();
        const std::string png = render::encode_png(window_->pixel_width(), window_->pixel_height(), px);
        if (auto st = fs::write_file_atomic(path, png); !st) {
            B3ED_ERROR("{}", st.error().message);
            return 1;
        }
        B3ED_INFO("screenshot saved: {}", fs::to_utf8(path));
        return 0;
    }

    struct Confirm {
        std::string what;  // что подтверждается: "quit", "close_all", "close:<id буфера>"
        Clock::time_point at;
    };
    struct PendingDialog {
        std::uint64_t id;
        ui::PathPickerMode mode;
        std::uint64_t buffer_id;  // «Сохранить как»: какой буфер
    };
    // Когда перестраивать строки дерева.
    struct SidebarKey {
        std::uint64_t revision = 0;
        const ProjectTree* tree = nullptr;
        std::filesystem::path active;
        friend bool operator==(const SidebarKey&, const SidebarKey&) = default;
    };

    platform::Platform* platform_;
    platform::Window* window_;
    render::Renderer* renderer_;
    render::GlyphCache glyphs_;
    render::FontSet fonts_;
    config::Settings* settings_;
    Connection settings_changed_;
    std::optional<std::filesystem::file_time_type> settings_mtime_;
    std::optional<std::filesystem::file_time_type> project_settings_mtime_;
    ui::FontMeasurer measurer_;
    PlatformClipboard clipboard_;
    GuiOptions options_;
    ui::EditorTheme theme_;
    float zoom_ = 0;  // Ctrl+= / Ctrl+-: поправка к font_size в логических пикселях

    // Порядок важен: буферы переживают виды (виджеты держат их документы, а соединения
    // on_saved — указатель на приложение).
    Workspace workspace_;
    std::unordered_map<std::uint64_t, Connection> saved_connections_;  // id буфера → on_saved
    std::unique_ptr<ProjectTree> project_;  // открытая папка
    std::unique_ptr<FileIndex> index_;      // файлы папки для Ctrl+P (фоновый обход)
    std::unique_ptr<ProjectSearch> search_;  // Find in Files (фоновый поиск)
    // Подсветка синтаксиса: один поток разбора, подсветка на буфер (общая для его видов).
    std::unique_ptr<syntax::SyntaxService> syntax_;
    std::unordered_map<std::uint64_t, std::unique_ptr<syntax::Highlighter>> highlighters_;
    std::unordered_map<std::uint64_t, std::string> syntax_override_;  // Set Syntax: id языка или "plain"
    std::unordered_map<std::uint64_t, std::string> languages_;  // id буфера → язык при последнем attach_syntax
    // ---- поиск в файле
    std::optional<Finder> finder_;          // скомпилированный запрос панели (nullopt — пусто/ошибка)
    std::optional<FindQuery> finder_query_;
    std::size_t find_anchor_ = 0;           // откуда искать по мере набора
    struct FindCache {
        const ui::EditorController* editor = nullptr;
        std::uint64_t version = 0;
        std::optional<FindQuery> query;
        friend bool operator==(const FindCache&, const FindCache&) = default;
    };
    FindCache find_cache_;
    std::vector<TextRange> find_matches_;
    bool find_truncated_ = false;
    ui::EditorController* highlighted_editor_ = nullptr;
    // ---- результаты Find in Files
    std::uint64_t results_buffer_id_ = 0;
    std::map<std::size_t, ResultTarget> result_lines_;  // строка вкладки результатов → куда вести
    std::vector<TextRange> results_highlights_;
    std::optional<std::size_t> result_cursor_;           // строка текущего результата (F4)
    bool search_done_reported_ = true;
    bool pending_goto_result_ = false;
    bool index_dirty_ = false;              // файлы появились/исчезли — перестроить при Ctrl+P
    std::unique_ptr<platform::FileWatcher> watcher_;
    // Что сейчас наблюдаем: набор пересчитывается, только когда дерево или файлы изменились.
    struct WatchKey {
        const ProjectTree* tree = nullptr;
        std::uint64_t revision = 0;
        std::vector<std::filesystem::path> buffer_dirs;
        friend bool operator==(const WatchKey&, const WatchKey&) = default;
    };
    WatchKey watch_key_;
    commands::CommandRegistry registry_;
    ui::Keymap keymap_;
    std::optional<std::filesystem::file_time_type> keymap_mtime_;
    std::vector<ui::MenuItem> menus_;
    std::optional<std::filesystem::file_time_type> menu_mtime_;
    std::unique_ptr<ui::WidgetHost> host_;
    MainLayout* layout_ = nullptr;
    ui::SplitLayout* split_ = nullptr;
    ui::EditorGroup* group_ = nullptr;  // активная группа: новые файлы открываются в ней
    std::vector<std::string> empty_hint_;
    std::unordered_map<const ui::EditorWidget*, Buffer*> buffer_of_;  // вид (вкладка) → буфер
    std::unique_ptr<ui::QuickPanel> quick_;  // оверлеи
    std::unique_ptr<ui::MenuPopup> popup_;
    std::optional<std::size_t> menu_open_;
    std::vector<ui::MenuItem> context_menus_;    // меню "context.*" (правая кнопка)
    std::optional<std::size_t> context_menu_;    // открытое контекстное меню
    std::optional<std::pair<float, float>> pending_context_menu_;  // правый щелчок по дереву
    std::optional<std::pair<std::size_t, std::size_t>> pending_tree_drop_;  // строка → строка-каталог
    bool pending_overlay_accept_ = false;
    std::function<void()> after_close_;
    std::vector<std::string> recent_commands_;
    std::optional<PendingDialog> pending_dialog_;
    std::uint64_t dialog_id_ = 0;
    bool native_dialogs_failed_ = false;
    SidebarKey sidebar_key_;
    ui::Widget* focus_before_blur_ = nullptr;
    ui::Widget* focus_before_menu_ = nullptr;
    ui::Widget* focus_after_quick_ = nullptr;
    ui::EditorWidget* last_focused_view_ = nullptr;
    // Контекст привязок: активный редактор, состояние окна, настройки (позже — язык файла).
    ui::EditorContext editor_context_{[this]() -> const ui::EditorController* { return active_editor(); }};
    ui::LanguageContext language_context_{[this]() -> std::optional<ui::LanguageContext::Info> {
        // Язык вкладки, к которой применяются команды (поле ввода палитры — без языка).
        const auto* w = dynamic_cast<const ui::EditorWidget*>(host_->focus());
        if (!w) w = group_->active();
        if (!w) return std::nullopt;
        const Buffer* b = buffer_of(w);
        const syntax::LanguageSpec* spec = b ? language_spec(*b) : nullptr;
        if (!spec) return ui::LanguageContext::Info{};
        return ui::LanguageContext::Info{.id = std::string(spec->id), .scope = std::string(spec->scope)};
    }};
    ui::SettingsContext settings_context_{*settings_};
    ui::StateContext state_context_;
    ui::ContextChain contexts_;

    // ---- сессия (nullptr — без неё: --no-session или её ведёт другое окно)
    std::optional<fs::FileLock> session_lock_;  // переживает писателя
    std::unique_ptr<SessionWriter> session_;
    std::string session_instance_;                // префикс ключей несохранённых текстов
    std::optional<std::filesystem::path> session_folder_;  // чья сессия (nullopt — окна без папки)
    std::optional<Clock::time_point> session_due_;  // когда записать в фоне
    bool syntax_wait_ = true;                     // attach_syntax ждёт первый разбор
    struct PendingTabDrop {
        ui::EditorWidget* view;
        ui::TabDropTarget target;
    };
    std::optional<PendingTabDrop> pending_tab_drop_;

    std::optional<Confirm> confirm_;
    bool quit_ = false;
    std::string title_;
    std::string status_;
    bool status_error_ = false;
    bool force_redraw_ = true;
    std::uint64_t drawn_revision_ = 0;
    Selection last_primary_;
    const ui::EditorController* last_primary_owner_ = nullptr;
    double frame_ms_ = 0;
    StartupTrace trace_;
    bool first_frame_done_ = false;
};

}  // namespace

int run_gui(const GuiOptions& options) {
    StartupTrace trace;

    // Настройки: встроенные → settings.json → командная строка.
    config::Settings settings(config::builtin_schema());
    {
        std::vector<std::string> languages{"plain"};  // "[plain]" — файлы без языка
        for (const syntax::LanguageSpec& spec : syntax::Languages::builtin().specs()) languages.emplace_back(spec.id);
        settings.set_known_languages(std::move(languages));
    }
    GuiOptions opts = options;
    if (!opts.settings_file) {
        if (const auto dir = fs::config_dir()) opts.settings_file = *dir / "settings.json";
    }
    std::string settings_problem;
    if (opts.settings_file) {
        if (auto st = settings.load_user_file(*opts.settings_file); !st) settings_problem = st.error().message;
    }
    const auto cli = [&](std::string_view key, json::Value v) {
        if (auto st = settings.set(config::Layer::kCommandLine, key, std::move(v)); !st)
            B3ED_WARN("command line: {}", st.error().message);
    };
    if (opts.font) cli("font_face", *opts.font);
    if (opts.font_size) cli("font_size", *opts.font_size);
    if (opts.text_contrast) cli("text_contrast", *opts.text_contrast);
    trace.mark("settings");

    // Запросы подсветки для файлов из командной строки компилируются в фоне, пока
    // создаются окно и GL-контекст (десятки миллисекунд каждое — параллельно, а не подряд).
    std::vector<std::string_view> warm_languages;
    if (settings.get_bool("syntax_highlighting")) {
        for (const auto& f : opts.files) {
            std::error_code ec;
            if (std::filesystem::is_directory(f, ec)) continue;
            if (const auto id = syntax::Languages::builtin().detect(f, ""); id && std::ranges::find(warm_languages, *id) == warm_languages.end())
                warm_languages.push_back(*id);
        }
    }
    const std::jthread prewarm([warm_languages] {
        for (const std::string_view id : warm_languages) (void)syntax::Languages::builtin().get(id);
    });

    auto platform = platform::Platform::init();
    if (!platform) {
        B3ED_ERROR("{}", platform.error().message);
        return 1;
    }
    trace.mark("platform");
    auto window = platform->create_window({.title = "b3ed", .visible = true});
    if (!window) {
        B3ED_ERROR("{}", window.error().message);
        return 1;
    }
    trace.mark("window+GL");
    auto api = gl::load(&platform::Window::gl_proc_address);
    if (!api) {
        B3ED_ERROR("{}", api.error().message);
        return 1;
    }
    B3ED_INFO("window {}x{} px, scale {:.2f}; video: {}, OpenGL {} ({})", window->pixel_width(),
              window->pixel_height(), window->display_scale(), platform->video_driver(),
              reinterpret_cast<const char*>(api->GetString(gl::kVersion)),
              reinterpret_cast<const char*>(api->GetString(gl::kRenderer)));
    auto renderer = render::Renderer::create(*api);
    if (!renderer) {
        B3ED_ERROR("{}", renderer.error().message);
        return 1;
    }
    trace.mark("renderer");
    renderer->set_text_contrast(static_cast<float>(settings.get_number("text_contrast")));
    auto fonts = render::FontSet::load(settings.get_string("font_face"),
                                       static_cast<float>(settings.get_number("font_size")) * window->display_scale());
    if (!fonts) {
        B3ED_ERROR("{}", fonts.error().message);
        return 1;
    }
    trace.mark("font");
    // Файлы и папка открываются в конструкторе (ошибка одного — сообщение, остальные открываются).
    EditorApp app(*platform, *window, *renderer, std::move(*fonts), settings, opts, trace);
    trace.mark("documents");
    if (!settings_problem.empty()) app.show_error(settings_problem);
    for (const auto& d : settings.diagnostics()) B3ED_WARN("{}", d);
    if (!settings.diagnostics().empty()) app.show_error(settings.diagnostics().front());
    return app.run();
}

}  // namespace b3ed::app
