// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Приложение: окно с группой вкладок, строкой состояния и палитрой команд.
// Сшивает платформу (окно, события, буфер обмена), буферы (Workspace), дерево виджетов,
// кеймап, команды, настройки и автосохранение. Сплиты — следующая веха.

#include "app/gui_app.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

#include "config/settings.hpp"
#include "config/settings_file.hpp"
#include "core/document.hpp"
#include "core/indent.hpp"
#include "core/log.hpp"
#include "platform/fs.hpp"
#include "platform/window/window.hpp"
#include "render/gl.hpp"
#include "render/png.hpp"
#include "render/renderer.hpp"
#include "render/text/font.hpp"
#include "render/text/font_set.hpp"
#include "render/text/glyph_cache.hpp"
#include "ui/app_commands.hpp"
#include "ui/command_palette.hpp"
#include "ui/contexts.hpp"
#include "ui/editor_commands.hpp"
#include "ui/editor_group.hpp"
#include "ui/editor_widget.hpp"
#include "ui/font_measurer.hpp"
#include "ui/keymap.hpp"
#include "ui/status_bar.hpp"
#include "ui/widget.hpp"
#include "workspace/workspace.hpp"

namespace b3ed::app {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto kConfirmWindow = 3s;  // повторное нажатие подтверждает потерю правок
constexpr std::size_t kMaxPrimarySelection = std::size_t{1} << 20;

constexpr std::string_view kWelcome =
    "b3ed — be free editor\n"
    "\n"
    "Usage: b3ed [file...] [--font <name|path>] [--font-size <px>]\n"
    "\n"
    "Ctrl+Shift+P command palette · Ctrl+N new file · Ctrl+W close · Ctrl+Tab next tab\n"
    "Ctrl+S save · Ctrl+Z / Ctrl+Shift+Z undo / redo · Ctrl+D next occurrence\n"
    "Ctrl+Alt+Up/Down add cursor · Ctrl+= / Ctrl+- zoom · Ctrl+Q quit\n";

// Опции редактора из настроек (+ определение отступов по содержимому файла).
ui::EditorOptions editor_options_from_settings(const TextSnapshot& text, const config::Settings& s) {
    const IndentStyle configured{.use_tabs = !s.get_bool("translate_tabs_to_spaces"),
                                 .width = static_cast<int>(s.get_int("tab_size"))};
    return ui::EditorOptions{
        .indent = s.get_bool("detect_indentation") ? detect_indentation(text, configured) : configured,
        .auto_indent = s.get_bool("auto_indent"),
        .scroll_margin_lines = static_cast<float>(s.get_int("scroll_margin")),
        .scroll_beyond_last_line = s.get_bool("scroll_past_end"),
        .word_wrap = s.get_bool("word_wrap"),
    };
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

// Корень окна: группа вкладок сверху, строка состояния снизу.
class MainLayout final : public ui::Widget {
public:
    explicit MainLayout(ui::FontMeasurer& measurer)
        : measurer_(&measurer), group_(add_child(std::make_unique<ui::EditorGroup>(measurer))),
          status_(add_child(std::make_unique<ui::StatusBar>())) {}

    ui::EditorGroup& group() noexcept { return *group_; }
    ui::StatusBar& status_bar() noexcept { return *status_; }

    void layout() override {
        const render::Rect& b = bounds();
        const float sh = std::round(measurer_->line_height() * 1.25F);
        group_->set_bounds({b.x, b.y, b.w, std::max(0.0F, b.h - sh)});
        status_->set_bounds({b.x, b.bottom() - sh, b.w, sh});
    }

private:
    ui::FontMeasurer* measurer_;
    ui::EditorGroup* group_;
    ui::StatusBar* status_;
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
        auto root = std::make_unique<MainLayout>(measurer_);
        layout_ = root.get();
        group_ = &root->group();
        host_ = std::make_unique<ui::WidgetHost>(std::move(root));
        group_->set_tab_provider([this](const ui::EditorWidget& e) { return tab_info(e); });
        group_->on_close_requested = [this](ui::EditorWidget& e) { close_view(e); };
        group_->on_new_requested = [this] { new_file(); };
        palette_ = std::make_unique<ui::CommandPalette>(registry_, keymap_, measurer_, glyphs_, clipboard_);
        palette_->on_mouse_accept = [this](const std::string& name) { pending_command_ = name; };

        settings_changed_ = settings_->on_change().connect([this](const std::vector<std::string>& keys) {
            apply_settings(keys);
        });
        if (options_.settings_file) settings_mtime_ = fs::modification_time(*options_.settings_file);
        configure_auto_save();

        const auto st = ui::register_editor_commands(registry_, [this] { return active_editor(); });
        B3ED_VERIFY_MSG(st.has_value(), "editor commands registered twice");
        register_app_commands();
        // Порядок цепочки не важен: ключи у провайдеров не пересекаются.
        contexts_.add(*palette_);
        contexts_.add(editor_context_);
        contexts_.add(settings_context_);
        load_keymap();

        layout();
        for (const auto& file : options_.files) open_file(file);
        if (workspace_.buffers().empty()) open_view(workspace_.new_untitled(options_.files.empty() ? kWelcome : ""));
        if (ui::EditorWidget* e = group_->active())
            e->controller().scroll_to(0, options_.scroll_lines * measurer_.line_height());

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
    // ---- буферы и виды
    Buffer* buffer_of(const ui::EditorWidget* view) const {
        const auto it = buffer_of_.find(view);
        return it == buffer_of_.end() ? nullptr : it->second;
    }

    // Редактор, к которому применяются команды editor.*: в фокусе (вкладка или поле ввода
    // палитры), иначе активная вкладка; nullptr — вкладок нет.
    ui::EditorController* active_editor() {
        if (auto* w = dynamic_cast<ui::EditorWidget*>(host_->focus())) return &w->controller();
        ui::EditorWidget* active = group_->active();
        return active ? &active->controller() : nullptr;
    }
    Buffer* active_buffer() const { return buffer_of(group_->active()); }

    std::vector<ui::EditorWidget*> views_of(const Buffer& b) const {
        std::vector<ui::EditorWidget*> out;
        std::ranges::copy_if(group_->editors(), std::back_inserter(out),
                             [&](const ui::EditorWidget* e) { return buffer_of(e) == &b; });
        return out;
    }

    // Новый вид буфера — вкладкой в группе (активной).
    ui::EditorWidget& open_view(Buffer& b) {
        if (!saved_connections_.contains(b.id())) {
            saved_connections_[b.id()] = b.on_saved().connect([this](const std::filesystem::path& path) {
                // Правим settings.json в самом b3ed — применяем сразу, не дожидаясь смены фокуса.
                std::error_code ec;
                if (options_.settings_file && std::filesystem::equivalent(path, *options_.settings_file, ec))
                    reload_config(true);
            });
        }
        auto editor = std::make_unique<ui::EditorWidget>(
            b.document_ptr(), measurer_, clipboard_, glyphs_,
            editor_options_from_settings(b.document().text(), *settings_));
        editor->set_caret_blink(settings_->get_bool("caret_blink"));
        ui::EditorWidget* view = editor.get();
        buffer_of_[view] = &b;  // до add: группа сразу спросит заголовок вкладки
        group_->add(std::move(editor));
        return *view;
    }

    // Открыть файл (уже открытый — переключиться на его вкладку).
    void open_file(const std::filesystem::path& path) {
        auto opened = workspace_.open(path);
        if (!opened) {
            report_problem(opened.error().message);
            return;
        }
        Buffer& b = *opened->buffer;
        if (!opened->opened) {
            if (const auto views = views_of(b); !views.empty()) {
                group_->activate(*views.front());
                return;
            }
        }
        open_view(b);
        if (!b.load_warning().empty()) report_problem(b.load_warning());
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
            workspace_.close(*b);
        }
    }

    void remove_view(ui::EditorWidget& view) {
        if (last_focused_view_ == &view) last_focused_view_ = nullptr;
        if (focus_before_blur_ == &view) focus_before_blur_ = nullptr;
        if (last_primary_owner_ == &view.controller()) last_primary_owner_ = nullptr;
        (void)group_->remove(view);  // активной становится последняя использованная
        buffer_of_.erase(&view);
    }

    void close_all() {
        std::vector<Buffer*> all;
        for (const auto& b : workspace_.buffers()) all.push_back(b.get());
        if (!may_discard(all, "close_all", "app.close_all")) return;
        while (ui::EditorWidget* e = group_->active()) close_view(*e, true);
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
    std::string key_hint(std::string_view command) const {
        if (auto keys = keymap_.shortcut_for(command)) return ui::display_keys(*keys);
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

    void layout() {
        const render::Rect window{0, 0, static_cast<float>(window_->pixel_width()),
                                  static_cast<float>(window_->pixel_height())};
        host_->set_bounds(window);
        if (palette_->is_open()) palette_->place(window);
    }

    // ---- события
    void handle(const platform::Event& ev) {
        using namespace platform;
        if (std::holds_alternative<KeyEvent>(ev) || std::holds_alternative<TextInputEvent>(ev) ||
            std::holds_alternative<MouseButtonEvent>(ev))
            host_->activity();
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
            if (palette_->is_open()) close_palette();
            open_file(fs::from_utf8(d->path));
        }
    }

    void on_window_focus(bool gained) {
        if (gained) {
            // Фокус возвращается туда, где был; конфиг могли поправить в другом окне.
            host_->set_focus(focus_before_blur_ ? focus_before_blur_ : group_->active());
            focus_before_blur_ = nullptr;
            reload_config(false);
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

    // --exec: "имя", "имя {json-аргументы}" или "type:текст" (набор текста в активный редактор).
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

    // Команды приложения (имена и заголовки — в ui/app_commands.hpp: по ним проверяются
    // кеймап и палитра).
    void register_app_commands() {
        const auto title_of = [](std::string_view name) {
#define B3ED_TITLE(id, n, t) \
    if (name == (n)) return std::string_view(t);
            B3ED_APP_COMMANDS(B3ED_TITLE)
#undef B3ED_TITLE
            return std::string_view{};
        };
        const auto add_with_args = [&](std::string_view name, commands::Handler fn) {
            const auto st = registry_.add({std::string(name), std::string(title_of(name)), true}, std::move(fn));
            B3ED_VERIFY_MSG(st.has_value(), "app command registered twice");
        };
        const auto add = [&](std::string_view name, auto fn) {
            const auto st = registry_.add({std::string(name), std::string(title_of(name)), false},
                                          [fn](const json::Object&) -> Status {
                                              fn();
                                              return {};
                                          });
            B3ED_VERIFY_MSG(st.has_value(), "app command registered twice");
        };
        add("app.save", [this] { save(); });
        add("app.save_all", [this] { save_all(); });
        add("app.quit", [this] { request_quit(); });
        add("app.new_file", [this] { new_file(); });
        add("app.close_file", [this] {
            if (ui::EditorWidget* e = group_->active()) close_view(*e);
        });
        add("app.close_all", [this] { close_all(); });
        add("app.next_file", [this] { group_->cycle(1); });
        add("app.previous_file", [this] { group_->cycle(-1); });
        add_with_args("app.select_file", [this](const json::Object& args) -> Status {
            const json::Value* index = args.find("index");
            if (!index || !index->as_integer() || *index->as_integer() < 0)
                return Error{0, R"(app.select_file: "index" (non-negative integer) is required)"};
            group_->activate_index(static_cast<std::size_t>(*index->as_integer()));  // нет такой — ничего
            return {};
        });
        add("app.reopen_closed_file", [this] {
            if (auto path = workspace_.pop_closed()) {
                open_file(*path);
            } else {
                set_status("No recently closed files", false);
            }
        });
        add("app.zoom_in", [this] { zoom(1); });
        add("app.zoom_out", [this] { zoom(-1); });
        add("app.zoom_reset", [this] { zoom(0); });
        add("app.reload_config", [this] { reload_config(true); });
        add("app.toggle_auto_save", [this] { toggle_auto_save(); });
        add("app.command_palette", [this] { palette_->is_open() ? close_palette() : open_palette(); });
        add("palette.select_next", [this] { palette_->move_selection(1); });
        add("palette.select_previous", [this] { palette_->move_selection(-1); });
        add("palette.page_down", [this] { palette_->move_page(1); });
        add("palette.page_up", [this] { palette_->move_page(-1); });
        add("palette.accept", [this] { palette_accept(); });
        add("palette.cancel", [this] { close_palette(); });
        // Все имена из списка должны получить обработчик (проверка при старте).
#define B3ED_CHECK(id, n, t) B3ED_VERIFY_MSG(registry_.find(n) != nullptr, "app command without a handler: " n);
        B3ED_APP_COMMANDS(B3ED_CHECK)
#undef B3ED_CHECK
    }

    // ---- палитра команд
    void open_palette() {
        palette_->open();
        palette_->place(host_->root().bounds());
        host_->show_overlay(*palette_, [this] { close_palette(); });
        host_->set_focus(&palette_->input());
    }

    void close_palette() {
        palette_->close();
        host_->hide_overlay();
        host_->set_focus(group_->active());
    }

    void palette_accept() {
        if (!palette_->is_open()) return;
        auto name = palette_->accept();
        close_palette();  // до выполнения: команда должна действовать на вкладку, а не на поле ввода
        if (name) execute(*name);
    }

    // После пачки событий: отложенная команда, автосохранение, вкладки, заголовок, IME.
    void after_events() {
        if (auto name = std::exchange(pending_command_, std::nullopt)) {  // выбор в палитре мышью
            close_palette();
            execute(*name);
        }
        // Вкладка потеряла фокус (палитра, другая вкладка, окно) — повод для on_focus_change.
        auto* focused_view = dynamic_cast<ui::EditorWidget*>(host_->focus());
        if (!buffer_of(focused_view)) focused_view = nullptr;  // поле ввода палитры — не вкладка
        if (last_focused_view_ && last_focused_view_ != focused_view) {
            if (Buffer* b = buffer_of(last_focused_view_)) b->auto_save().on_editor_blur(Clock::now());
        }
        last_focused_view_ = focused_view;
        // Таймеры — после каждой пачки событий: пока мышь двигается (автопрокрутка),
        // таймаут ожидания может вообще не наступать.
        on_timers();

        group_->refresh_tabs();  // ● изменённых, имена после сохранения (сравнение — внутри)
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
        if (confirm_ && now - confirm_->at > kConfirmWindow) {
            confirm_.reset();
            status_.clear();
            force_redraw_ = true;
        }
    }

    bool needs_redraw() const { return force_redraw_ || host_->revision() != drawn_revision_; }

    // ---- автосохранение
    void configure_auto_save() {
        const auto mode = AutoSave::parse_mode(settings_->get_string("auto_save")).value_or(AutoSave::Mode::kOff);
        workspace_.configure_auto_save(mode, std::chrono::milliseconds(settings_->get_int("auto_save_delay")));
        force_redraw_ = true;  // индикатор в строке состояния
    }

    // Успешное автосохранение молчит; конфликт и ошибка — одно сообщение.
    void report_auto_save(const Buffer::AutoSaveOutcome& outcome) {
        if (!outcome.message.empty()) set_status(outcome.message, true);
    }

    void toggle_auto_save() {
        const bool enable = workspace_.auto_save_mode() == AutoSave::Mode::kOff;
        const json::Value value(enable ? "after_delay" : "off");
        if (options_.settings_file) {
            // Пишем в settings.json, сохраняя комментарии и оформление; применится перечитыванием.
            if (auto st = config::write_user_setting(*options_.settings_file, "auto_save", value); !st) {
                set_status(st.error().message, true);
                return;
            }
            reload_config(true);
        } else if (auto st = settings_->set(config::Layer::kUser, "auto_save", value); !st) {
            set_status(st.error().message, true);
            return;
        }
        if ((workspace_.auto_save_mode() != AutoSave::Mode::kOff) != enable) {  // перекрыто, например, командной строкой
            set_status("Auto Save: the setting is overridden", true);
            return;
        }
        set_status(enable ? std::format("Auto Save on: {} ms after the last edit", settings_->get_int("auto_save_delay"))
                          : std::string("Auto Save off"),
                   false);
    }

    // ---- настройки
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
        if (changed("tab_size")) measurer_.set_tab_width(static_cast<int>(settings_->get_int("tab_size")));
        if (changed("auto_save") || changed("auto_save_delay")) configure_auto_save();
        for (ui::EditorWidget* e : group_->editors()) {
            if (changed("caret_blink")) e->set_caret_blink(settings_->get_bool("caret_blink"));
            ui::EditorController& c = e->controller();
            c.set_options(editor_options_from_settings(c.document().text(), *settings_));
            if (changed("tab_size")) c.invalidate_layout();
        }
        force_redraw_ = true;
    }

    std::optional<std::filesystem::path> keybindings_file() const {
        if (!options_.settings_file) return std::nullopt;
        return options_.settings_file->parent_path() / "keybindings.json";
    }

    // Встроенный кеймап + пользовательский keybindings.json поверх.
    void load_keymap() {
        std::vector<std::string> diags;
        ui::Keymap k = ui::default_keymap(&registry_, &diags, &contexts_);
        for (const auto& d : diags) B3ED_ERROR("{}", d);  // ошибка в встроенном файле — баг сборки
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
        for (const std::string_view cmd : {"app.new_file", "app.command_palette", "app.reopen_closed_file"}) {
            const commands::CommandInfo* info = registry_.find(cmd);
            if (const auto keys = keymap_.shortcut_for(cmd); info && keys)
                hint.push_back(std::format("{}   {}", info->title, ui::display_keys(*keys)));
        }
        group_->set_empty_hint(std::move(hint));
    }

    // Перечитать settings.json и keybindings.json (force — без проверки времени изменения).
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

    // ---- команды приложения
    void save() {
        Buffer* b = active_buffer();
        if (!b) return;
        if (!b->path()) {
            set_status("No file name: run \"b3ed <file>\" (Save As dialog: next milestone)", true);
            return;
        }
        // Явное сохранение — решение пользователя: перезаписывает и изменённый на диске файл.
        if (auto st = b->save(); !st) {
            set_status(st.error().message, true);
            return;
        }
        set_status(std::format("Saved {}", b->name()), false);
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
        set_status(untitled ? std::format("Saved {} files; {} untitled skipped (Save As: next milestone)", saved, untitled)
                            : std::format("Saved {} files", saved),
                   untitled != 0);
    }

    void request_quit() {
        std::vector<Buffer*> all;
        for (const auto& b : workspace_.buffers()) all.push_back(b.get());
        if (may_discard(all, "quit", "app.quit")) quit_ = true;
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
        for (ui::EditorWidget* e : group_->editors()) e->controller().invalidate_layout();
        palette_->input().controller().invalidate_layout();
        force_redraw_ = true;
    }

    void set_status(std::string text, bool error) {
        status_ = std::move(text);
        status_error_ = error;
        force_redraw_ = true;
    }

    void update_title() {
        const Buffer* b = active_buffer();
        std::string title = b ? std::format("{}{} — b3ed", b->is_modified() ? "● " : "", b->name()) : std::string("b3ed");
        if (title != title_) {
            title_ = std::move(title);
            window_->set_title(title_);
        }
    }

    // ---- отрисовка
    void update_status_bar() {
        const ui::EditorWidget* view = group_->active();
        const ui::EditorController* active = active_editor();
        // Ошибка редактора (например, «нечего вставлять») важнее общего сообщения.
        const bool editor_error = active && !active->last_error().empty();
        const std::string message = for_status_bar(editor_error ? active->last_error() : status_);
        const bool error = editor_error || status_error_;
        if (!view) {
            layout_->status_bar().set("", message, "", error);
            return;
        }
        const ui::EditorController& c = view->controller();
        const Document& doc = c.document();
        const TextSnapshot& text = doc.text();
        const Selection& p = c.selections().primary();
        const std::size_t line = text.line_of_offset(p.head);
        // Колонка — визуальная (табы раскрыты), как в Sublime/VS Code.
        const std::string before = text.substr(text.line_start(line), p.head - text.line_start(line));
        const auto col = static_cast<std::size_t>(std::lround(measurer_.layout(before).width / measurer_.cell_width())) + 1;
        const IndentStyle& indent = c.options().indent;

        std::string left = std::format("Ln {}, Col {}", line + 1, col);
        if (c.selections().size() > 1) left += std::format("   {} cursors", c.selections().size());
        if (!p.empty()) left += std::format("   ({} selected)", p.length());
        std::string auto_save;
        if (const Buffer* b = buffer_of(view); b && b->auto_save().enabled())
            auto_save = b->auto_save().conflict() ? "Auto Save: paused   " : "Auto Save   ";
        std::string right = std::format("{}{}{} {}   {}{}   {}   {:.1f} ms", auto_save,
                                        c.word_wrap_active() ? "Wrap   " : "", indent.use_tabs ? "Tabs:" : "Spaces:",
                                        indent.width, to_string(doc.encoding()), doc.has_bom() ? " BOM" : "",
                                        to_string(doc.line_ending()), frame_ms_);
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

    platform::Platform* platform_;
    platform::Window* window_;
    render::Renderer* renderer_;
    render::GlyphCache glyphs_;
    render::FontSet fonts_;
    config::Settings* settings_;
    Connection settings_changed_;
    std::optional<std::filesystem::file_time_type> settings_mtime_;
    ui::FontMeasurer measurer_;
    PlatformClipboard clipboard_;
    GuiOptions options_;
    ui::EditorTheme theme_;
    float zoom_ = 0;  // Ctrl+= / Ctrl+-: поправка к font_size в логических пикселях

    // Порядок важен: буферы переживают виды (виджеты держат их документы, а соединения
    // on_saved — указатель на приложение).
    Workspace workspace_;
    std::unordered_map<std::uint64_t, Connection> saved_connections_;  // id буфера → on_saved
    commands::CommandRegistry registry_;
    ui::Keymap keymap_;
    std::optional<std::filesystem::file_time_type> keymap_mtime_;
    std::unique_ptr<ui::WidgetHost> host_;
    MainLayout* layout_ = nullptr;
    ui::EditorGroup* group_ = nullptr;
    std::unordered_map<const ui::EditorWidget*, Buffer*> buffer_of_;  // вид (вкладка) → буфер
    std::unique_ptr<ui::CommandPalette> palette_;  // показывается оверлеем
    std::optional<std::string> pending_command_;
    ui::Widget* focus_before_blur_ = nullptr;
    ui::EditorWidget* last_focused_view_ = nullptr;
    // Контекст привязок: активный редактор, палитра, настройки (позже — панели, язык файла).
    ui::EditorContext editor_context_{[this]() -> const ui::EditorController* { return active_editor(); }};
    ui::SettingsContext settings_context_{*settings_};
    ui::ContextChain contexts_;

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
    // Файлы открываются в конструкторе (ошибка одного — сообщение, остальные открываются).
    EditorApp app(*platform, *window, *renderer, std::move(*fonts), settings, opts, trace);
    trace.mark("documents");
    if (!settings_problem.empty()) app.show_error(settings_problem);
    for (const auto& d : settings.diagnostics()) B3ED_WARN("{}", d);
    if (!settings.diagnostics().empty()) app.show_error(settings.diagnostics().front());
    return app.run();
}

}  // namespace b3ed::app
