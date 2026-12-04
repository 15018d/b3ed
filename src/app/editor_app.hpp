// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// EditorApp — приложение: окно с меню, деревом проекта, вкладками, строкой состояния и
// оверлеями. Сшивает платформу, буферы, папку проекта, дерево виджетов, кеймап, меню,
// команды, настройки, сессию. Внутренний заголовок src/app: методы — по файлам подсистем
// (editor_app.cpp — цикл и события, app_views — вкладки и сплиты, app_project — папка и
// файлы, app_find — поиск и Ctrl+P, app_files — внешние изменения, диалоги, автосохранение,
// app_commands — команды, оверлеи, меню, app_settings — настройки и подсветка,
// app_session — сессия).

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#include "core/completion.hpp"
#include "app/find_session.hpp"
#include "app/gui_app.hpp"
#include "app/main_layout.hpp"
#include "app/theme_service.hpp"
#include "config/settings.hpp"
#include "config/settings_file.hpp"
#include "core/document.hpp"
#include "core/find.hpp"
#include "core/indent.hpp"
#include "core/log.hpp"
#include "core/utf8.hpp"
#if B3ED_WITH_TOOLS
#include "lsp/client.hpp"
#include "lsp/completion.hpp"
#include "lsp/locations.hpp"
#include "lsp/servers.hpp"
#include "lsp/workspace_edit.hpp"
#endif
#include "platform/file_watcher.hpp"
#include "platform/fs.hpp"
#include "platform/window/window.hpp"
#include "plugins/completions.hpp"
#include "plugins/decorations.hpp"
#if B3ED_WITH_TOOLS
#include "plugins/language_service.hpp"
#endif
#include "plugins/panels.hpp"
#include "plugins/quick_pick.hpp"
#include "plugins/service.hpp"
#include "render/gl.hpp"
#include "render/png.hpp"
#include "render/renderer.hpp"
#include "render/text/font.hpp"
#include "render/text/font_set.hpp"
#include "render/text/glyph_cache.hpp"
#if B3ED_WITH_TOOLS
#include "syntax/highlighter.hpp"
#endif
#include "ui/app_commands.hpp"
#include "ui/completion_popup.hpp"
#include "ui/contexts.hpp"
#include "ui/editor_commands.hpp"
#include "ui/editor_group.hpp"
#include "ui/editor_widget.hpp"
#include "ui/font_measurer.hpp"
#include "ui/info_popup.hpp"
#include "ui/keymap.hpp"
#include "ui/menu.hpp"
#include "ui/path_picker.hpp"
#include "ui/quick_panel.hpp"
#include "ui/settings_dialog.hpp"
#include "ui/widget.hpp"
#if B3ED_WITH_TOOLS
#include "workspace/file_index.hpp"
#endif
#include "workspace/file_loader.hpp"
#include "workspace/file_ops.hpp"
#include "workspace/file_reader.hpp"
#include "workspace/file_saver.hpp"
#if B3ED_WITH_TOOLS
#include "workspace/git.hpp"
#endif
#include "workspace/navigation_history.hpp"
#if B3ED_WITH_TOOLS
#include "workspace/project_search.hpp"
#include "workspace/project_tree.hpp"
#endif
#include "workspace/session.hpp"
#include "workspace/session_restorer.hpp"
#include "workspace/workspace.hpp"

namespace b3ed::plugins { struct Effects; }
namespace b3ed::app {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr std::size_t kMaxPrimarySelection = std::size_t{1} << 20;
constexpr std::size_t kMaxRecentCommands = 20;
// Сессия пишется в фоне после действий пользователя и при выходе.
constexpr auto kSessionSaveDelay = 2s;
constexpr auto kStatusTtl = 6s;
constexpr auto kErrorStatusTtl = 12s;

inline FileFilter file_filter_from_settings(const config::Settings& s) {
    return FileFilter{
        .folder_exclude = s.get_strings("folder_exclude_patterns"),
        .file_exclude = s.get_strings("file_exclude_patterns"),
#if B3ED_WITH_TOOLS
        .respect_gitignore = s.get_bool("respect_gitignore"),
#endif
    };
}

// Раскладка сплитов: виджет ↔ сессия (одна и та же форма дерева).
inline SessionLayout to_session_layout(const ui::SplitShape& shape) {
    SessionLayout out;
    out.row = shape.row;
    out.weights.assign(shape.weights.begin(), shape.weights.end());
    for (const ui::SplitShape& c : shape.children) out.children.push_back(to_session_layout(c));
    return out;
}

inline ui::SplitShape to_split_shape(const SessionLayout& layout) {
    ui::SplitShape out;
    out.row = layout.row;
    for (const double w : layout.weights) out.weights.push_back(static_cast<float>(w));
    for (const SessionLayout& c : layout.children) out.children.push_back(to_split_shape(c));
    return out;
}

// Буфер обмена ОС для редакторов.
class PlatformClipboard final : public ui::Clipboard {
public:
    explicit PlatformClipboard(platform::Platform& p) noexcept : platform_(&p) {}
    std::string text() override { return platform_->clipboard_text(); }
    void set_text(std::string_view text) override { platform_->set_clipboard_text(text); }
    std::string primary_text() override { return platform_->primary_selection_text(); }
    void set_primary_text(std::string_view text) override {
        platform_->set_primary_selection_text(text);
    }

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
              render::FontSet fonts, config::Settings& settings, GuiOptions options,
              StartupTrace trace, ThemeService& themes);
    void show_error(std::string text);
    int run();

private:
    // ================================================================ виджеты
    void build_widgets();
    void configure_group(ui::EditorGroup& g);
    void drop_tab(ui::EditorWidget& view, const ui::TabDropTarget& target);
    void cancel_tab_drag();
    static std::optional<ui::SplitDirection> parse_direction(const json::Object& args);
    static void copy_view_state(const ui::EditorWidget& from, ui::EditorWidget& to);
    void split_active(ui::SplitDirection direction);
    void focus_group(ui::EditorGroup* g);
    void move_view(ui::SplitDirection direction);
    void move_view_to(ui::EditorWidget& view, ui::EditorGroup& target,
                      std::optional<std::size_t> index = std::nullopt);
    void join_groups();
    static ui::EditorGroup* group_of(const ui::EditorWidget* view);
    std::vector<ui::EditorWidget*> all_views() const;
    void register_contexts();
    std::string overlay_name() const;
    void layout();

    // ================================================================ буферы и виды
    Buffer* buffer_of(const ui::EditorWidget* view) const;
    ui::EditorController* active_editor();
    Buffer* active_buffer() const;
    std::vector<ui::EditorWidget*> views_of(const Buffer& b) const;
    ui::EditorWidget& open_view(Buffer& b, std::optional<std::size_t> index = std::nullopt,
                                bool activate_now = true);
    void on_saved(const std::filesystem::path& path);
    void open_file(const std::filesystem::path& path, std::function<void()> on_open = {});
    void poll_reads();
    void poll_open_files();
    void cancel_reads();
    void cancel_reload(std::uint64_t id);
    void request_reload(Buffer& buffer, bool automatic);
    void finish_initial_files();
    bool activate_existing_view(const Buffer& b);
    void activate_view(ui::EditorWidget& view);
    void new_file();
    void close_view(ui::EditorWidget& view, bool force = false);
    void remove_view(ui::EditorWidget& view);
    void close_all();
    void close_views(const std::vector<ui::EditorWidget*>& views, bool force = false);
    bool may_discard(const std::vector<Buffer*>& buffers, std::function<void(bool)> proceed,
                     bool whole_workspace = false);
    void save_before_discard(std::vector<std::uint64_t> ids, std::function<void()> proceed);

    // Сочетание команды для подсказок ("Ctrl+W") или, если его нет, её заголовок.
    std::string key_hint(std::string_view command, const json::Object& args = {}) const {
        if (auto keys = keymap_.shortcut_for(command, args, &contexts_)) return ui::display_keys(*keys);
        const commands::CommandInfo* info = registry_.find(command);
        return info ? std::format("\"{}\"", info->title) : std::string(command);
    }
    bool composing(const Buffer& b) const;
    ui::TabInfo tab_info(const ui::EditorWidget& view) const;

    // ================================================================ папка проекта
    void open_folder(const std::filesystem::path& path);
    void close_folder();
    static bool same_folder(const std::optional<std::filesystem::path>& a,
                            const std::filesystem::path& b);
    std::optional<std::filesystem::path> project_settings_file() const;
    void set_project(const std::filesystem::path& path);
    void clear_project();
#if B3ED_WITH_TOOLS
    ProjectTree::Node* sidebar_node(std::size_t row) const;
    void update_sidebar();
    void sidebar_toggle(std::size_t row);
    void sidebar_open(std::size_t row);
    void focus_sidebar();
    void reveal_in_sidebar();

#endif
    // ================================================================ события
    void handle(const platform::Event& ev);
    void on_window_focus(bool gained);
    void on_key(const platform::KeyEvent& k);

    // Выполнить команду реестра; ошибка — в статус-бар.
    void execute(std::string_view name, const json::Object& args = {}) {
        if (auto st = registry_.execute(name, args); !st) set_status(st.error().message, true);
    }
    void run_exec(std::string_view spec);
    void reload_plugins();
    bool plugin_owner_active(std::uint64_t generation, std::string_view owner) const;
    void release_plugin_contributions(std::string owner);
    void poll_plugins();
    void apply_plugin_edit_commands(const plugins::Update& update, plugins::Effects plan);
    void plugin_log(std::string message, bool error = false);
    void show_plugin_log();
    plugins::Context plugin_context(Buffer* buffer = nullptr);
    void plugin_event(std::string name, Buffer* buffer);
    void plugin_document_changed(std::uint64_t buffer, const DocumentChange& change);
    void poll_plugin_changes();
    struct PluginPick;
    std::string plugin_focus_context() const;
    std::string plugin_widget_focus_context(ui::Widget* focus) const;
    std::string_view plugin_ui_context_error(const plugins::Update& source, bool allow_picker = false) const;
    void show_plugin_pick(const plugins::Update& source, plugins::QuickPickRequest request);
    void reject_plugin_pick(const plugins::Update& source, std::int64_t token, std::string reason, bool invoke = true);
    void reply_plugin_pick(const plugins::Update& source, std::int64_t token, json::Value answer, bool user, bool invoke = true);
    void cancel_plugin_pick(std::string reason, bool notify = true, bool user = false, std::string_view owner = {});
    void poll_plugin_pick();
    void apply_plugin_panels(const plugins::Update& source, std::span<const plugins::PanelOperation> operations);
    void refresh_plugin_panel();
    void show_plugin_panel(const plugins::PanelStore::Key& key, bool focus);
    void hide_plugin_panel(bool document = false);
    bool document_panel_focused() const;
    void clear_plugin_panels(std::string_view owner = {});
    void select_plugin_panel();
    void close_plugin_panel(bool document = false);
    void poll_plugin_forms();
    void cancel_plugin_form_actions();
    void finish_plugin_form(const plugins::Update& source, std::span<const plugins::TaskOperation> tasks,
                            std::size_t commands, std::string message, bool error, bool pick = false);
    void plugin_form_action(std::size_t index);
    void capture_plugin_form();
    void run_plugin_form_action();
    void apply_plugin_decorations(const plugins::Update& source, std::span<const plugins::DecorationOperation> operations);
    void refresh_plugin_decorations(std::uint64_t buffer);

    // ================================================================ команды приложения
    static std::string_view app_command_title(std::string_view name);
    void add_command_with_args(std::string_view name, bool requires_args, commands::Handler fn);

    template <class Fn>
    void add_command(std::string_view name, Fn fn) {
        add_command_with_args(name, false, [fn](const json::Object&) -> Status {
            fn();
            return {};
        });
    }
    void register_app_commands();
    void register_terminal_commands();
    void terminal_toggle();
    void terminal_open();
    void terminal_hide();
    void terminal_close();
#if B3ED_WITH_TOOLS
    void terminal_poll();

#endif
    void register_file_commands();
    void register_view_commands();
    void register_preference_commands();
    void reload_themes();
    void poll_themes();
    void update_color_theme_preview();
    void apply_color_theme(const ui::EditorTheme& colors);
    void select_color_theme();
    void open_color_theme();
    void select_icon_theme();
    void open_icon_theme();
    void register_overlay_commands();

    // ================================================================ файлы и каталоги
    std::optional<std::filesystem::path> file_target() const;
    std::optional<std::filesystem::path> target_dir() const;
    bool is_project_root(const std::filesystem::path& p) const;
    void prompt_path(std::string name, std::string placeholder, const std::filesystem::path& base,
                     const std::string& initial, std::size_t select_len, std::string verb,
                     std::function<Status(const std::filesystem::path&)> action,
                     std::function<void(const std::filesystem::path&)> then);
    void reveal_path(const std::filesystem::path& p);
    void file_new(bool folder);
    void file_rename();
    void file_duplicate();
    void file_delete();
    void confirm_delete(const std::filesystem::path& target, bool permanent);
    void delete_path(const std::filesystem::path& target, bool permanent);
    void copy_target_path(bool relative);
    void find_in_folder();
    std::optional<std::size_t> tree_drop_row(float x, float y) const;
    void drop_tree_row(std::size_t row, std::size_t dir_row);
    void register_file_ops_commands();
    void register_sidebar_commands();
#if B3ED_WITH_TOOLS
    void sidebar_expand(ui::TreeView& t);
    void sidebar_collapse(ui::TreeView& t);
#endif

    // ================================================================ оверлеи
    bool overlay_open() const;
    void close_overlay(bool user_cancel = false);
    void defer(std::function<void()> action);
    void run_deferred();
    void overlay_move(int delta);
    void overlay_page(int dir);
    void overlay_accept();
    void show_quick_panel(ui::QuickPanelSpec spec);
    void open_command_palette();

    // ================================================================ подсветка синтаксиса

    static constexpr std::size_t kMaxHighlightSize = std::size_t{32}
                                                     << 20;  // больше — без подсветки
#if B3ED_WITH_TOOLS
    std::optional<std::string_view> language_for(const Buffer& b) const;
    std::string language_id(const Buffer& b) const;
    const syntax::LanguageSpec* language_spec(const Buffer& b) const;
    std::optional<std::string_view> detect_language(const Buffer& b) const;
    void attach_syntax(Buffer& b);
    void open_set_syntax();
#else
    static std::string language_id(const Buffer& /*buffer*/) { return std::string("plain"); }
#endif
    void open_set_line_ending();
    void reload_interface_font();
#if B3ED_WITH_TOOLS
    syntax::SyntaxService& syntax_service();
    const syntax::Languages& syntax_languages() const;
    std::shared_ptr<const syntax::Language> compiled_language(std::string_view id) const;
    void poll_language_catalog();

#endif
    // ================================================================ поиск в файле

    // Куда ведёт строка вкладки результатов Find in Files.
    struct ResultTarget {
        std::filesystem::path path;
        TextPosition start;
        TextPosition end;
    };

    static constexpr std::size_t kMaxFindMatches = 10000;
    std::optional<ui::FindPanel::Field> find_field() const;
    ui::EditorController* find_target() const;
    void show_find(ui::FindMode mode);
    void close_find();
    void update_find(bool move_selection);
    void poll_find();
    void start_document_search(DocumentSearch::Mode mode, bool move_selection = false);
    void request_find_action(DocumentSearch::Mode mode);
    bool continue_find_actions();
    void apply_find_replacements(const FindSession::Pending& pending, const DocumentSearch::Reply& reply);
    void sync_find_scope(bool capture_seed = false);
    std::optional<std::vector<TextRange>> current_find_scope() const;
    void toggle_find_selection();
    void show_find_selection();
    void remember_find(bool explicit_action = false);
    void step_find_history(int direction);
    void clear_find_history();

    void update_find_status(std::string_view suffix = {});
    void find_all();
    void register_find_commands();
    void step_find_field(int direction);

    // ================================================================ Find in Files
    Buffer& results_buffer();
    static void write_results(Document& doc, std::size_t offset, std::size_t erase,
                              std::string_view text);
    void set_results_highlights();
    void run_find_in_files();
    void toggle_preview_item();
    void apply_preview();
    void poll_preview();
    std::string display_path(const std::filesystem::path& p) const;
    void drain_project_search();
    void goto_result();
    void step_result(int direction);
    void open_result(const ResultTarget& t);

    // ---- Ctrl+P: файлы папки и открытые файлы; "имя:строка", ":строка" — строка в текущем
    static constexpr std::size_t kMaxGotoItems = 500;
    static std::pair<std::string_view, std::optional<std::size_t>> split_line_suffix(
        std::string_view q);
#if B3ED_WITH_TOOLS
    std::string display_dir(const std::filesystem::path& file) const;
#else
    static std::string display_dir(const std::filesystem::path& file) {
        return fs::to_utf8(file.parent_path());
    }
#endif
    void open_goto_file(std::string_view initial);
    void open_goto_symbol();
#if B3ED_WITH_TOOLS
    void symbols_poll();

#endif
    std::vector<ui::QuickItem> goto_items(std::string_view query) const;
    void goto_line(std::size_t line);
    void process_file_changes();
    void check_external_change(Buffer& b);
    void compare_with_disk(Buffer* buffer);
    void poll_disk_comparison();
    void revert_file();
    void update_watches();
    std::filesystem::path dialog_start_dir() const;
    static platform::FileDialogKind native_kind(ui::PathPickerMode mode);
    static std::string suggested_name(ui::PathPickerMode mode, const Buffer* b);
    void show_file_dialog(ui::PathPickerMode mode, const Buffer* target = nullptr,
                          std::function<void()> saving_started = {});
    void show_builtin_dialog(ui::PathPickerMode mode, const std::filesystem::path& start,
                             const std::string& suggested, std::uint64_t buffer_id,
                             std::function<void()> saving_started = {});
    void on_file_dialog(const platform::FileDialogEvent& r);
    void dialog_result(ui::PathPickerMode mode, std::uint64_t buffer_id,
                       const std::vector<std::filesystem::path>& paths,
                       const std::function<void()>& saving_started = {});
    void load_menu();
    void refresh_menu_bar();
    void open_settings(std::string_view category = {});
    std::vector<ui::MenuRow> menu_rows(const ui::MenuItem& menu,
                                       const ui::ContextProvider* contexts = nullptr);
    void append_plugin_menu(std::string_view menu, std::vector<ui::MenuRow>& rows);
    void place_menu_popup();
    void open_menu(std::size_t index, bool select_first);
    void step_menu(int delta);
    void activate_menu_item();
    void open_context_menu(std::string_view id, float x, float y);

    // ================================================================ цикл
    void after_events();
    std::optional<std::chrono::milliseconds> next_timeout() const;
    void on_timers();
    bool needs_redraw() const;

    // ================================================================ автосохранение
    void configure_auto_save();
    void report_auto_save(const Buffer::AutoSaveOutcome& outcome);
    void auto_save_buffer(Buffer& buffer);
    bool defer_disk_action(std::span<Buffer* const> buffers, std::function<void()> action,
                           std::string owner = {});
    void poll_disk_actions();
    bool write_setting(std::string_view key, const json::Value& value);
    void toggle_auto_save();

    // ================================================================ настройки
    float font_px() const;
    void apply_settings(const std::vector<std::string>& keys);
    std::optional<std::filesystem::path> config_file(std::string_view name) const;
    std::optional<std::filesystem::path> keybindings_file() const;
    std::optional<std::filesystem::path> menu_file() const;
    void open_config_file(const std::optional<std::filesystem::path>& file,
                          std::string_view template_text);
    void open_text_view(std::string name, std::string_view text);
    void load_keymap();
    void reload_config(bool force);
    void report_problem(const std::string& message);
    void report_settings_load(const Status& st);

    // ================================================================ сохранение, выход, масштаб
    void save();
    void save_as();
    void save_all();
    bool request_save(Buffer& buffer, const std::filesystem::path& destination, bool save_as,
                      bool automatic, std::optional<DocumentSnapshot> snapshot = std::nullopt);
    void poll_saves();
    bool saving_path(const std::filesystem::path& path) const;
    bool defer_saves(const std::vector<Buffer*>& buffers, std::string key,
                     std::function<void()> action, bool cancel = false);
    void request_quit(bool discard = false);
    void remember_last_session();

    // ================================================================ сессия
    void start_session(const std::optional<std::filesystem::path>& folder_arg);
    static Result<fs::FileLock> lock_session(const std::filesystem::path& state,
                                             const std::optional<std::filesystem::path>& folder);
    void attach_session(const std::filesystem::path& state,
                        const std::optional<std::filesystem::path>& folder, fs::FileLock lock);
    void switch_session(const std::optional<std::filesystem::path>& folder);
    void save_before_leaving();
    void touch_session();
    Session capture_session(bool keep_unsaved = true) const;
    void restore_session();
    void poll_session_restore();
    void apply_session_restore(RestoredSession restored, bool merge);
    Buffer* adopt_session_buffer(std::unique_ptr<Buffer> loaded, const SessionBuffer& saved,
                                 std::vector<std::string>& warnings);
    void restore_session_layout(const Session& saved, std::span<Buffer* const> buffers);
    bool wait_for_session_restore(std::function<void()> action);
    void zoom(int dir);
    void reload_font();
    void set_status(std::string text, bool error);
    void update_title();

    // ================================================================ отрисовка
    void update_status_bar();
    void draw();
    std::string for_status_bar(std::string msg) const;
    int save_screenshot(const std::filesystem::path& path) const;

    // ================================================================ git (app_git.cpp)
    bool git_enabled() const;
    // Начать отслеживать буфер (файл в репозитории): исходный текст в git — в фоне.
    void git_track(const Buffer& b, bool force = false);
    void git_forget(std::uint64_t buffer);
    // Всё заново: исходные тексты открытых файлов и статус папки (фокус, изменения в .git).
    void git_refresh();
    void git_request_status();
    void git_poll();                          // результаты фонового git
    void git_update(Clock::time_point now);   // отметки изменений и blame (с задержкой)
    void git_apply_changes(const Buffer& b);  // отметки — всем видам буфера
    // Отметки буфера, актуальные для текущего текста (досчитать сейчас, если устарели);
    // nullptr — файл не в git или исходник ещё не пришёл (сообщение — в строке состояния).
    std::string git_blame_text() const;  // для строки состояния
#if B3ED_WITH_TOOLS
    ui::TreeDecoration git_decoration(const std::filesystem::path& path) const;
    std::vector<std::filesystem::path> git_watch_dirs() const;
    void git_blame_file();
    void git_open_blame_view(const Buffer& b);
    void register_git_commands();

#endif
    // ================================================================ LSP (app_lsp.cpp)
#if B3ED_WITH_TOOLS
    struct LspServer;
    struct LspDiagnostic {
        std::size_t start = 0;
        std::size_t end = 0;
        std::uint8_t severity = 0;  // 0 — ошибка, 1 — предупреждение, 2 — сведения, 3 — подсказка
        std::string message;
        json::Value raw;
    };
    void lsp_reload_specs();
    void lsp_attach(Buffer& b);
    void lsp_detach(std::uint64_t buffer);
    void lsp_restart();
    void lsp_reconcile_specs(const std::vector<lsp::ServerSpec>& previous);
    void lsp_saved(const Buffer& b);
    void lsp_poll();
    void lsp_flush();
    void lsp_flush_buffer(std::uint64_t buffer);
    void lsp_on_notification(LspServer& server, const std::string& method,
                             const json::Value& params);
    void lsp_apply_diagnostics(const Buffer& b);
    const LspDiagnostic* lsp_diagnostic_at_caret() const;
    std::string lsp_status_counts() const;
    // Сервер и документ для активной вкладки (сначала отправить правки); nullptr — нет.
    struct LspTarget;
    struct LspSource;
    std::optional<LspTarget> lsp_target();
    bool lsp_source_current(const LspSource& source) const;
    void lsp_find_locations(bool references);
    void lsp_open_location(const lsp::Location& location, lsp::Encoding encoding, bool select,
                           NavigationPoint origin);
#endif
    std::optional<NavigationPoint> navigation_point() const;
    void navigate_history(bool forward);
    void cancel_navigation();
    void navigation_poll();
    struct NavigationRequest {
        NavigationPoint target;
        std::optional<NavigationPoint> origin;
        std::optional<NavigationPoint> guard;
#if B3ED_WITH_TOOLS
        std::optional<lsp::Location> location;
        lsp::Encoding encoding = lsp::Encoding::kUtf16;
#endif
        std::optional<std::size_t> history_index;
        bool forward = false;
        bool select = false;
        std::uint64_t sequence = 0;
        std::uint64_t source_version = 0;
    };
    void start_navigation(NavigationRequest request);
    bool wait_for_saved_navigation(const NavigationRequest& request);
    bool navigation_current(const NavigationRequest& request) const;
    void finish_navigation(NavigationRequest request, Buffer& buffer);
    void navigation_failed(const NavigationRequest& request, const std::string& message);
#if B3ED_WITH_TOOLS
    struct EditRevision {
        std::uint64_t text = 0;
        std::optional<std::int64_t> lsp;
    };
    struct EditContext {
        lsp::Encoding encoding = lsp::Encoding::kUtf16;
        std::uint64_t source = 0;
        std::weak_ptr<bool> lifetime;
        std::map<std::uint64_t, EditRevision> revisions;
    };
    using EditCompletion = std::function<void(const Status&, std::size_t)>;
    struct EditOperation {
        std::vector<lsp::DocumentEdit> edits;
        EditContext context;
        std::function<bool()> valid;
        EditCompletion complete;
        std::uint64_t sequence = 0;
        std::optional<FileLoader::Buffers> loaded = std::nullopt;
    };
    EditContext capture_edit_context(LspServer& server, std::uint64_t source) const;
    void start_workspace_edit(std::vector<lsp::DocumentEdit> edits, EditContext context,
                              std::function<bool()> valid, EditCompletion complete);
    void workspace_edit_poll();
    struct CodeActions;
    void lsp_code_actions(std::string_view kind = {});
    bool code_actions_current(const CodeActions& state) const;
    void code_actions_fail(CodeActions& state, std::string message);
    void show_code_actions_panel(const std::shared_ptr<CodeActions>& state);
    void code_action_select(const std::shared_ptr<CodeActions>& state, std::size_t index);
    void code_action_apply(const std::shared_ptr<CodeActions>& state);
    void code_action_command(const std::shared_ptr<CodeActions>& state);
    void code_action_refresh_context(CodeActions& state);
    void code_actions_poll();
    void lsp_apply_edit(LspServer& server, const json::Value& params, lsp::Client::EditReply reply);
    struct Rename;
    void lsp_rename();
    void rename_error(Rename& state, std::string message);
    void rename_request(const std::shared_ptr<Rename>& state, std::string name);
    void lsp_format(bool selection_only);
    void cancel_formatting(bool report);
    void formatting_poll();
    struct FormatRequest;
    void apply_formatting(const std::shared_ptr<FormatRequest>& request,
                          std::vector<TextReplacement> edits);
    void lsp_hover();
    void lsp_goto_diagnostic(int direction);
    void lsp_show_log();
    void close_hover();
    void register_lsp_commands();

#endif
    // ================================================================ автодополнение
    // (app_completion.cpp)
    void completion_changed(std::uint64_t buffer, const DocumentChange& change);
    void completion_after_events();  // набор, движение каретки — фильтр, новый запрос, закрытие
    void completion_request(bool explicit_invoke, std::string_view trigger);
    void request_plugin_completions(bool explicit_invoke, std::string_view trigger);
    void apply_plugin_completions(const plugins::Update& source, plugins::CompletionSpec spec);
    void completion_show();  // ранжировать по префиксу и показать (пусто — закрыть)
    void completion_accept(std::size_t row);
    void completion_close();
    bool completion_visible() const;
    void signature_request();
    void signature_close();
    bool signature_visible() const;
    // Всплывающие окна у каретки (hover, дополнение, параметры) — закрыть: смена вкладки,
    // щелчок мимо, потеря фокуса.
    void close_popups();
    void register_completion_commands();

    struct PendingDialog {
        std::uint64_t id;
        ui::PathPickerMode mode;
        std::uint64_t buffer_id;  // «Сохранить как»: какой буфер
        std::function<void()> saving_started;
    };
    // Когда перестраивать строки дерева.
    struct SidebarKey {
        std::uint64_t revision = 0;
        std::uint64_t git_revision = 0;
        const void* tree = nullptr;
        std::filesystem::path active;
        friend bool operator==(const SidebarKey&, const SidebarKey&) = default;
    };

    platform::Platform* platform_;
    platform::Window* window_;
    render::Renderer* renderer_;
    render::GlyphCache glyphs_;
    render::FontSet fonts_;
    std::optional<render::FontSet> interface_fonts_;
    config::Settings* settings_;
    Connection settings_changed_;
    std::optional<std::filesystem::file_time_type> settings_mtime_;
    std::optional<std::filesystem::file_time_type> project_settings_mtime_;
    ui::FontMeasurer measurer_;
    ui::FontMeasurer interface_measurer_;
    PlatformClipboard clipboard_;
    GuiOptions options_;
    ui::EditorTheme theme_;
    ui::EditorTheme configured_theme_;
    std::string color_preview_id_;
    bool color_preview_applied_ = false;
    ui::IconTheme icon_theme_;
    ThemeService* themes_;
    std::vector<ThemeChoice> icon_theme_choices_{{"builtin", "b3ed File Icons"}, {"none", "None"}};
    std::vector<ThemeChoice> theme_choices_{{"dark", "b3ed Dark"}, {"light", "b3ed Light"}};
    std::optional<std::vector<std::string>> font_families_;
    bool font_catalog_requested_ = false;
    float zoom_ = 0;  // Ctrl+= / Ctrl+-: поправка к font_size в логических пикселях

    // Порядок важен: буферы переживают виды (виджеты держат их документы, а соединения
    // on_saved — указатель на приложение).
    Workspace workspace_;
    struct OpeningFile {
        std::filesystem::path path;
        NavigationRequest guard;
        std::shared_ptr<FileReader::Ticket> ticket;
        bool initial = false;
        std::function<void()> on_open;
    };
    struct ReadingBuffer {
        std::filesystem::path path;
        Buffer::ReloadSource source;
        bool automatic;
        std::shared_ptr<FileReader::Ticket> ticket;
    };
    std::unique_ptr<FileReader> file_reader_;
    struct DiskComparison {
        std::uint64_t id;
        std::filesystem::path path;
        std::uint64_t version;
        std::shared_ptr<FileReader::Ticket> ticket;
    };
    std::optional<DiskComparison> disk_comparison_;
    std::vector<OpeningFile> opening_;
    std::unordered_map<std::uint64_t, ReadingBuffer> reloading_;
    std::optional<std::filesystem::path> initial_active_path_;
    bool initial_files_pending_ = false;
    bool initial_files_cancelled_ = false;
    struct SaveIntent {
        std::filesystem::path destination;
        bool save_as;
        bool automatic;
    };
    struct QueuedSave {
        DocumentSnapshot snapshot;
        SaveIntent intent;
    };
    struct SavingBuffer {
        DocumentSnapshot snapshot;
        SaveIntent intent;
        SavePolicy policy;
        std::shared_ptr<FileSaver::Ticket> ticket;
        std::optional<QueuedSave> next;
        std::optional<QueuedSave> auto_after;
    };
    struct SavingAction {
        std::vector<std::uint64_t> buffers;
        std::function<void()> apply;
    };
    std::unique_ptr<FileSaver> file_saver_;
    std::unordered_map<std::uint64_t, SavingBuffer> saving_;
    std::unordered_map<std::uint64_t, std::string> save_errors_;
    std::map<std::string, SavingAction, std::less<>> saving_actions_;
    struct DiskAction {
        std::vector<std::shared_ptr<FileVerifier::Ticket>> tickets;
        std::function<void()> apply;
        std::string owner;
    };
    std::vector<DiskAction> disk_actions_;
#if B3ED_WITH_TOOLS
    std::unique_ptr<terminal::Session> terminal_session_;
    std::vector<std::unique_ptr<terminal::Session>> retired_terminals_;
#endif
    NavigationHistory navigation_history_;
    std::unordered_map<std::uint64_t, Connection> navigation_connections_;
    std::unordered_map<ui::EditorWidget*, std::uint64_t> navigation_views_;
    std::uint64_t next_navigation_view_ = 1;
    std::optional<NavigationRequest> navigation_request_;
#if B3ED_WITH_TOOLS
    struct SymbolPicker {
        std::uint64_t buffer = 0;
        NavigationPoint origin;
        std::unique_ptr<syntax::Highlighter> parser;
        std::uint64_t version = 0;
        std::uint64_t revision = 0;
        bool published = false;
    };
#endif
    std::unique_ptr<FileLoader> navigation_loader_;
    std::unordered_map<std::uint64_t, Connection> saved_connections_;  // id буфера → on_saved
#if B3ED_WITH_TOOLS
    std::unique_ptr<ProjectTree> project_;                             // открытая папка
    std::unique_ptr<FileIndex> index_;       // файлы папки для Ctrl+P (фоновый обход)
    std::unique_ptr<ProjectSearch> search_;  // Find in Files (фоновый поиск)
#endif
    FindSession find_;
#if B3ED_WITH_TOOLS
    // Подсветка синтаксиса: один поток разбора, подсветка на буфер (общая для его видов).
    std::unique_ptr<syntax::SyntaxService> syntax_;
    std::shared_ptr<SymbolPicker> symbol_picker_;
#endif
    std::unique_ptr<plugins::Service> plugins_;
    std::shared_ptr<const plugins::Catalog> plugin_catalog_;
#if B3ED_WITH_TOOLS
    std::unique_ptr<plugins::LanguageService> language_loader_;
    std::shared_ptr<const plugins::LanguageCatalog> language_catalog_;
#endif
    std::uint64_t plugin_generation_ = 0;
    std::set<std::string, std::less<>> plugin_owners_;
    int plugin_depth_ = 0;
    std::shared_ptr<plugins::CancellationState> plugin_command_resource_;
    int plugin_reload_depth_ = 0;
    bool plugin_startup_pending_ = false;
    std::shared_ptr<PluginPick> plugin_pick_;
    plugins::PanelStore plugin_panels_;
    struct PluginForm {
        std::uint64_t buffer = 0;
        std::uint64_t revision = 0;
        std::uint64_t version = 0;
        std::string path;
        std::string language;
        std::shared_ptr<plugins::CancellationState> action;
        std::vector<std::string> values;
        std::map<std::pair<std::string, std::string>, std::int64_t> tasks;
        std::size_t commands = 0;
        std::size_t picks = 0;
        std::string message;
        bool busy = false;
        bool error = false;
    };
    std::map<plugins::PanelStore::Key, PluginForm> plugin_forms_;
    struct PluginView { std::uint64_t buffer = 0; std::uint64_t version = 0; std::string path; };
    std::map<plugins::PanelStore::Key, PluginView> plugin_views_;
    struct PendingViewNavigation { plugins::PanelStore::Key key; std::uint64_t revision; plugins::SourceRange range; };
    std::optional<PendingViewNavigation> pending_view_navigation_;
    struct PendingFormAction { plugins::PanelStore::Key key; std::uint64_t revision; std::size_t index; };
    std::optional<PendingFormAction> pending_form_action_;
    plugins::DecorationStore plugin_decorations_;
    struct PluginChange {
        std::uint64_t previous = 0;
        std::uint64_t version = 0;
        std::int64_t count = 0;
        std::string cause;
        int depth = 0;
    };
    std::map<std::uint64_t, PluginChange> plugin_changes_;
    std::map<std::uint64_t, Connection> plugin_changed_connections_;
    struct PluginDock {
        std::optional<plugins::PanelStore::Key> active;
        std::optional<plugins::PanelStore::Key> displayed;
        std::uint64_t revision = 0;
    };
    PluginDock plugin_output_;
    PluginDock plugin_document_;
    std::string plugin_log_;
#if B3ED_WITH_TOOLS
    std::unordered_map<std::uint64_t, std::unique_ptr<syntax::Highlighter>> highlighters_;
#endif
    std::unordered_map<std::uint64_t, std::string>
        syntax_override_;  // Set Syntax: id языка или "plain"
    std::unordered_map<std::uint64_t, std::string>
        languages_;  // id буфера → язык при последнем attach_syntax
    // ---- результаты Find in Files
    struct PreviewFile {
        std::filesystem::path path;
        std::string digest;
        bool included = true;
        std::map<std::size_t, bool> matches;  // номера строк «до» и выбор пользователя
    };
    struct ReplacePreview {
        std::string replacement;
        std::map<std::filesystem::path, std::pair<std::uint64_t, std::uint64_t>> open_versions;
        std::map<std::size_t, PreviewFile> files;  // ключ — строка заголовка файла
        bool applying = false;
        bool finished = false;
        std::size_t next_line = 0;
        std::size_t changed = 0;
        std::size_t skipped = 0;
        std::shared_ptr<FileReader::Ticket> read;
        std::shared_ptr<FileSaver::Ticket> write;
    };
    std::optional<ReplacePreview> replace_preview_;
    std::uint64_t results_buffer_id_ = 0;
    std::map<std::size_t, ResultTarget> result_lines_;  // строка вкладки результатов → куда вести
    std::vector<TextRange> results_highlights_;
    std::optional<std::size_t> result_cursor_;  // строка текущего результата (F4)
    bool search_done_reported_ = true;
    bool pending_goto_result_ = false;
    bool index_dirty_ = false;  // файлы появились/исчезли — перестроить при Ctrl+P
    std::unique_ptr<platform::FileWatcher> watcher_;
    // Что сейчас наблюдаем: набор пересчитывается, только когда дерево или файлы изменились.
    struct WatchKey {
        const void* tree = nullptr;
        std::uint64_t revision = 0;
        std::vector<std::filesystem::path> buffer_dirs;
        friend bool operator==(const WatchKey&, const WatchKey&) = default;
    };
    WatchKey watch_key_;
    commands::CommandRegistry registry_;
    ui::Keymap keymap_;
    std::optional<std::filesystem::file_time_type> keymap_mtime_;
    std::vector<ui::MenuItem> menus_;
    std::vector<std::size_t> menu_bar_indices_;
    std::optional<std::filesystem::file_time_type> menu_mtime_;
    std::unique_ptr<ui::WidgetHost> host_;
    MainLayout* layout_ = nullptr;
    ui::SplitLayout* split_ = nullptr;
    ui::EditorGroup* group_ = nullptr;  // активная группа: новые файлы открываются в ней
    std::vector<ui::EditorGroup::StartAction> start_actions_;
    std::unordered_map<const ui::EditorWidget*, Buffer*> buffer_of_;  // вид (вкладка) → буфер
    std::unique_ptr<ui::QuickPanel> quick_;                           // оверлеи
    std::unique_ptr<ui::SettingsDialog> settings_dialog_;
    ui::Widget* focus_before_settings_ = nullptr;
    std::unique_ptr<ui::MenuPopup> popup_;
    std::vector<std::function<void()>> menu_actions_;  // снимок действий видимых строк
    std::optional<std::size_t> menu_open_;
    std::vector<ui::MenuItem> context_menus_;  // меню "context.*" (правая кнопка)
    std::optional<std::size_t> context_menu_;  // открытое контекстное меню
    std::optional<std::pair<float, float>> pending_context_menu_;  // правый щелчок по дереву
    std::optional<std::pair<std::size_t, std::size_t>>
        pending_tree_drop_;  // строка → строка-каталог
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
    ui::EditorContext editor_context_{
        [this]() -> const ui::EditorController* { return active_editor(); }};
    ui::LanguageContext language_context_{[this]() -> std::optional<ui::LanguageContext::Info> {
        // Язык вкладки, к которой применяются команды (поле ввода палитры — без языка).
        const auto* w = dynamic_cast<const ui::EditorWidget*>(host_->focus());
        if (!w) w = group_->active();
        if (!w) return std::nullopt;
#if B3ED_WITH_TOOLS
        const Buffer* b = buffer_of(w);
        const syntax::LanguageSpec* spec = b ? language_spec(*b) : nullptr;
        if (!spec) return ui::LanguageContext::Info{};
        return ui::LanguageContext::Info{.id = std::string(spec->id),
                                         .scope = std::string(spec->scope)};
#else
        return ui::LanguageContext::Info{};
#endif
    }};
    ui::SettingsContext settings_context_{*settings_};
    ui::StateContext state_context_;
    ui::ContextChain contexts_;

#if B3ED_WITH_TOOLS
    // ---- git
    std::unique_ptr<git::GitService> git_;
    struct GitBuffer {
        std::optional<std::string>
            base;  // текст в git; nullopt — нет (новый файл) или ещё не пришёл
        bool base_known = false;
        std::optional<std::uint64_t>
            diff_version;  // версия документа, для которой посчитаны отметки
        std::vector<LineChange> changes;
        std::vector<git::BlameLine> blame;
        std::optional<std::uint64_t> blame_version;
        std::optional<std::uint64_t> blame_requested;
        std::filesystem::path
            git_dir;  // <корень>/.git — наблюдать (индекс, HEAD); пусто — не каталог
    };
    std::unordered_map<std::uint64_t, GitBuffer> git_buffers_;
    // Статус папки: точные пути (файлы и их каталоги-предки) и целые поддеревья (игнорируемые,
    // неотслеживаемые каталоги).
    std::map<std::filesystem::path, ui::TreeDecoration> git_marks_;
    std::vector<std::pair<std::filesystem::path, ui::TreeDecoration>> git_subtrees_;
    std::uint64_t git_status_revision_ = 0;
    std::filesystem::path git_project_dir_;           // .git папки проекта (пусто — нет)
    std::optional<Clock::time_point> git_diff_due_;   // пересчёт отметок после правок
    std::optional<Clock::time_point> git_blame_due_;  // blame — после паузы в наборе
    std::optional<std::uint64_t> git_blame_view_;     // открыть вид blame, когда он придёт

    // ---- LSP
    struct LspServer {
        std::string name;
        std::filesystem::path root;
        std::optional<fs::FileLock> storage_lock;
        std::unique_ptr<lsp::Client> client;
        std::shared_ptr<bool> lifetime = std::make_shared<bool>(true);
    };
    struct LspDoc {
        LspServer* server = nullptr;
        std::string uri;
        std::int64_t version = 1;
        json::Array pending;        // изменения для didChange (инкрементальные)
        bool pending_full = false;  // отправить весь текст
        bool dirty = false;
        std::vector<LspDiagnostic> diagnostics;
        std::uint64_t diagnostics_text_version = 0;
        Connection changed;
    };
    // Контекст исходного документа для отложенного ответа языкового сервера.
    struct LspSource {
        std::uint64_t buffer = 0;
        std::uint64_t version = 0;
        std::string uri;
        LspServer* server = nullptr;
    };
    struct LspTarget {
        LspServer* server;
        LspDoc* doc;
        Buffer* buffer;
        ui::EditorWidget* view;
        LspSource source() const {
            return {buffer->id(), buffer->document().version(), doc->uri, server};
        }
    };
    std::vector<lsp::ServerSpec> lsp_specs_;
    std::set<std::string> lsp_missing_;  // программы серверов, которых нет в PATH
    std::vector<std::unique_ptr<LspServer>> lsp_servers_;
    std::unordered_map<std::uint64_t, LspDoc>
        lsp_docs_;  // после серверов: соединения уходят раньше
    std::unique_ptr<ui::InfoPopup> hover_;
    bool hover_open_ = false;
    struct FormatRequest {
        LspSource source;
        bool selection_only = false;
        SelectionSet selections;
    };
    std::shared_ptr<FormatRequest> formatting_;
    std::weak_ptr<CodeActions> code_actions_;
    std::weak_ptr<CodeActions> executing_code_action_;
    std::optional<EditOperation> workspace_edit_;
    std::unique_ptr<FileLoader> workspace_edit_loader_;
#endif
    // ---- автодополнение и подсказка параметров
    struct Completion {
        std::uint64_t buffer = 0;
        ui::EditorWidget* view = nullptr;
        std::string plugin;
        bool from_plugin = false;
        std::uint64_t version = 0;
        std::size_t word_start = 0;  // начало дополняемого слова
        completion::CompletionList list;
        std::vector<completion::RankedItem> ranked;
        std::string prefix;
        std::size_t caret = 0;  // конец слова; правки за его пределами закрывают список
        std::vector<TextChange> pending_changes;  // перенос ответа, пока сервер занят
        bool waiting = true;                      // ответ сервера ещё не пришёл
    };
#if B3ED_WITH_TOOLS
    struct PopupRequest {
        lsp::Client* client = nullptr;
        std::weak_ptr<bool> lifetime;
        lsp::Client::RequestId id = 0;
        void cancel() {
            if (client && !lifetime.expired()) client->cancel(id);
            id = 0;
            client = nullptr;
            lifetime.reset();
        }
    };
    PopupRequest completion_request_;
    PopupRequest signature_request_;
#endif
    std::optional<Completion> completion_;  // открыто (или ждём ответ — тогда список пуст)
    std::unique_ptr<ui::CompletionPopup> completion_popup_;
    std::uint64_t completion_generation_ = 0;  // ответы на устаревшие запросы — не показывать
    std::optional<std::size_t> pending_completion_click_;
    std::string typed_;  // набранное в этой пачке событий (повод для автодополнения)
    std::unique_ptr<ui::InfoPopup> signature_popup_;
    bool signature_open_ = false;
    std::uint64_t signature_generation_ = 0;
    std::size_t signature_caret_ = 0;
    std::uint64_t signature_buffer_ = 0;
    std::uint64_t signature_version_ = 0;  // версия документа при запросе: правка — спросить заново
    Clock::time_point status_time_;        // когда показано сообщение (информационные гаснут сами)

    // ---- сессия (nullptr — без неё: --no-session или её ведёт другое окно)
    std::optional<fs::FileLock> session_lock_;  // переживает писателя
    std::unique_ptr<SessionWriter> session_;
    std::unique_ptr<SessionRestorer> session_restorer_;
    NavigationRequest session_restore_guard_;
    std::vector<std::filesystem::path> session_closed_while_loading_;
    std::function<void()> session_restore_action_;
    std::string session_instance_;                         // префикс ключей несохранённых текстов
    std::optional<std::filesystem::path> session_folder_;  // чья сессия (nullopt — окна без папки)
    std::optional<Clock::time_point> session_due_;         // когда записать в фоне
    bool syntax_wait_ = true;                              // attach_syntax ждёт первый разбор
    struct PendingTabDrop {
        ui::EditorWidget* view;
        ui::TabDropTarget target;
    };
    std::optional<PendingTabDrop> pending_tab_drop_;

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

}  // namespace b3ed::app
