// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Приложение: одно окно с одним редактором, строкой состояния и палитрой команд.
// Сшивает платформу (окно, события, буфер обмена), дерево виджетов, кеймап, команды,
// настройки и автосохранение. Вкладки и сплиты — следующая веха (менеджер документов).

#include "app/gui_app.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <memory>
#include <string>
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
#include "ui/editor_widget.hpp"
#include "ui/font_measurer.hpp"
#include "ui/keymap.hpp"
#include "ui/status_bar.hpp"
#include "ui/widget.hpp"
#include "workspace/auto_save.hpp"
#include "workspace/document_file.hpp"

namespace b3ed::app {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto kQuitConfirmWindow = 3s;
constexpr std::size_t kMaxPrimarySelection = std::size_t{1} << 20;

constexpr std::string_view kWelcome =
    "b3ed — be free editor\n"
    "\n"
    "Usage: b3ed [file] [--font <name|path>] [--font-size <px>]\n"
    "\n"
    "Ctrl+Shift+P command palette · Ctrl+S save · Ctrl+Z / Ctrl+Shift+Z undo / redo\n"
    "Ctrl+D next occurrence · Ctrl+Alt+Up/Down add cursor · Ctrl+L line\n"
    "Ctrl+= / Ctrl+- zoom · Ctrl+Q quit\n";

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

// Корень окна: редактор сверху, строка состояния снизу.
class MainLayout final : public ui::Widget {
public:
    MainLayout(ui::FontMeasurer& measurer, std::unique_ptr<ui::EditorWidget> editor)
        : measurer_(&measurer), editor_(add_child(std::move(editor))),
          status_(add_child(std::make_unique<ui::StatusBar>())) {}

    ui::EditorWidget& editor() noexcept { return *editor_; }
    ui::StatusBar& status_bar() noexcept { return *status_; }

    void layout() override {
        const render::Rect& b = bounds();
        const float sh = std::round(measurer_->line_height() * 1.25F);
        editor_->set_bounds({b.x, b.y, b.w, std::max(0.0F, b.h - sh)});
        status_->set_bounds({b.x, b.bottom() - sh, b.w, sh});
    }

private:
    ui::FontMeasurer* measurer_;
    ui::EditorWidget* editor_;
    ui::StatusBar* status_;
};

class EditorApp {
public:
    EditorApp(platform::Platform& platform, platform::Window& window, render::Renderer& renderer,
              render::FontSet fonts, const std::shared_ptr<Document>& doc, std::optional<std::filesystem::path> path,
              config::Settings& settings, GuiOptions options, StartupTrace trace)
        : platform_(&platform),
          window_(&window),
          renderer_(&renderer),
          glyphs_(renderer),
          fonts_(std::move(fonts)),
          settings_(&settings),
          measurer_(fonts_, static_cast<int>(settings.get_int("tab_size"))),
          clipboard_(platform),
          path_(std::move(path)),
          options_(std::move(options)),
          trace_(trace) {
        // Дерево виджетов. doc — копией: последний аргумент читает тот же документ.
        auto editor = std::make_unique<ui::EditorWidget>(doc, measurer_, clipboard_, glyphs_,
                                                         editor_options_from_settings(doc->text(), settings));
        auto root = std::make_unique<MainLayout>(measurer_, std::move(editor));
        layout_ = root.get();
        editor_ = &root->editor();
        host_ = std::make_unique<ui::WidgetHost>(std::move(root));
        host_->set_focus(editor_);
        palette_ = std::make_unique<ui::CommandPalette>(registry_, keymap_, measurer_, glyphs_, clipboard_);
        palette_->on_mouse_accept = [this](const std::string& name) { pending_command_ = name; };

        // Правки основного документа — для автосохранения (безымянный не сохраняется никогда).
        doc_changed_ = doc->on_change().connect([this](const DocumentChange&) {
            if (path_) auto_save_.on_edit(Clock::now());
        });
        if (path_) disk_mtime_ = fs::modification_time(*path_);

        settings_changed_ = settings_->on_change().connect([this](const std::vector<std::string>& keys) {
            apply_settings(keys);
        });
        if (options_.settings_file) settings_mtime_ = fs::modification_time(*options_.settings_file);
        configure_auto_save();
        editor_->set_caret_blink(settings_->get_bool("caret_blink"));
        layout();
        editor_->controller().scroll_to(0, options_.scroll_lines * measurer_.line_height());

        const auto st = ui::register_editor_commands(registry_, [this] { return active_editor(); });
        B3ED_VERIFY_MSG(st.has_value(), "editor commands registered twice");
        register_app_commands();
        // Порядок цепочки не важен: ключи у провайдеров не пересекаются.
        contexts_.add(*palette_);
        contexts_.add(editor_context_);
        contexts_.add(settings_context_);
        load_keymap();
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
                if (handle(*ev) == Action::Quit) return 0;
                ev = platform_->poll_event();  // разбираем всю очередь перед отрисовкой
            }
            after_events();
            if (quit_) return 0;
        }
    }

private:
    enum class Action { Continue, Quit };

    // Редактор, к которому применяются команды editor.*: в фокусе (основной или поле
    // ввода палитры), иначе основной.
    ui::EditorController* active_editor() {
        if (auto* w = dynamic_cast<ui::EditorWidget*>(host_->focus())) return &w->controller();
        return &editor_->controller();
    }

    Document& document() { return *editor_->controller().document_ptr(); }

    void layout() {
        const render::Rect window{0, 0, static_cast<float>(window_->pixel_width()),
                                  static_cast<float>(window_->pixel_height())};
        host_->set_bounds(window);
        if (palette_->is_open()) palette_->place(window);
    }

    // ---- события
    Action handle(const platform::Event& ev) {
        using namespace platform;
        if (std::holds_alternative<KeyEvent>(ev) || std::holds_alternative<TextInputEvent>(ev) ||
            std::holds_alternative<MouseButtonEvent>(ev))
            host_->activity();
        if (std::holds_alternative<CloseRequestEvent>(ev)) return request_quit();
        if (std::holds_alternative<ResizeEvent>(ev)) {  // размер или масштаб экрана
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
        } else if (const auto* w = std::get_if<WheelEvent>(&ev)) {
            host_->wheel(*w);
        }
        return quit_ ? Action::Quit : Action::Continue;
    }

    void on_window_focus(bool gained) {
        if (gained) {
            // Фокус возвращается туда, где был; конфиг могли поправить в другом окне.
            host_->set_focus(focus_before_blur_ ? focus_before_blur_ : editor_);
            focus_before_blur_ = nullptr;
            reload_config(false);
        } else {
            // Без фокуса окна каретка не мигает (процессор спит) и не рисуется.
            focus_before_blur_ = host_->focus();
            host_->set_focus(nullptr);
            auto_save_.on_window_blur(Clock::now());
        }
        force_redraw_ = true;
    }

    void on_key(const platform::KeyEvent& k) {
        const std::string pending = ui::format_keys(keymap_.pending());
        const ui::Keymap::Match m = keymap_.feed(k, &contexts_);
        switch (m.kind) {
            case ui::Keymap::Match::Kind::kPrefix:
                set_status(std::format("{} was pressed, waiting for the next key...", ui::format_keys(keymap_.pending())), false);
                break;
            case ui::Keymap::Match::Kind::kCommand:
                if (!pending.empty()) status_.clear();
                execute(m.binding->command, m.binding->args);
                break;
            case ui::Keymap::Match::Kind::kNone:
                if (m.cancelled_sequence) set_status(std::format("{} {} is not a command", pending, ui::format_chord({k.key, k.ch, k.mods})), true);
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
        const auto add = [&](std::string_view name, auto fn) {
            const auto st = registry_.add({std::string(name), std::string(title_of(name))},
                                          [fn](const json::Object&) -> Status {
                                              fn();
                                              return {};
                                          });
            B3ED_VERIFY_MSG(st.has_value(), "app command registered twice");
        };
        add("app.save", [this] { save(); });
        add("app.quit", [this] { quit_ = request_quit() == Action::Quit; });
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
        host_->set_focus(editor_);
    }

    void palette_accept() {
        if (!palette_->is_open()) return;
        auto name = palette_->accept();
        close_palette();  // до выполнения: команда должна действовать на основной редактор
        if (name) execute(*name);
    }

    // После пачки событий: отложенная команда, заголовок, область IME, primary selection.
    void after_events() {
        if (auto name = std::exchange(pending_command_, std::nullopt)) {  // выбор в палитре мышью
            close_palette();
            execute(*name);
        }
        // Редактор потерял фокус (палитра, окно) — повод для автосохранения on_focus_change.
        const bool editor_focused = host_->focus() == editor_;
        if (editor_had_focus_ && !editor_focused) auto_save_.on_editor_blur(Clock::now());
        editor_had_focus_ = editor_focused;
        // Таймеры — после каждой пачки событий: пока мышь двигается (автопрокрутка),
        // таймаут ожидания может вообще не наступать.
        on_timers();

        if (editor_->controller().revision() != seen_revision_) {
            seen_revision_ = editor_->controller().revision();
            update_title();
        }
        const ui::EditorController* active = active_editor();
        auto* active_widget = dynamic_cast<ui::EditorWidget*>(host_->focus());
        if (active_widget) {
            const render::Rect c = active_widget->caret_rect();
            window_->set_text_input_area(static_cast<int>(c.x), static_cast<int>(c.y), static_cast<int>(c.w),
                                         static_cast<int>(c.h));
        }
        // Выделенный текст становится «первичным выделением» (поведение X11).
        const Selection& p = active->selections().primary();
        if (!p.empty() && p.length() <= kMaxPrimarySelection && (p != last_primary_ || active != last_primary_owner_)) {
            clipboard_.set_primary_text(active->document().text().substr(p.start(), p.length()));
            last_primary_ = p;
            last_primary_owner_ = active;
        }
    }

    // ---- таймеры: виджеты (мигание, автопрокрутка), автосохранение, подтверждение выхода
    std::optional<std::chrono::milliseconds> next_timeout() const {
        std::optional<Clock::time_point> at = host_->next_tick();
        const auto earliest = [&](std::optional<Clock::time_point> t) {
            if (t && (!at || *t < *at)) at = t;
        };
        earliest(auto_save_.deadline());
        if (quit_armed_) earliest(quit_armed_at_ + kQuitConfirmWindow);
        if (!at) return std::nullopt;  // спим до события
        const auto now = Clock::now();
        if (*at <= now) return 0ms;
        return std::chrono::ceil<std::chrono::milliseconds>(*at - now);
    }

    void on_timers() {
        const auto now = Clock::now();
        host_->tick(now);
        if (auto_save_.due(now)) (void)auto_save_now(now);
        if (quit_armed_ && now - quit_armed_at_ >= kQuitConfirmWindow) {
            quit_armed_ = false;
            status_.clear();
            force_redraw_ = true;
        }
    }

    bool needs_redraw() const { return force_redraw_ || host_->revision() != drawn_revision_; }

    // ---- автосохранение
    void configure_auto_save() {
        const auto mode = AutoSave::parse_mode(settings_->get_string("auto_save")).value_or(AutoSave::Mode::kOff);
        auto_save_.configure(mode, std::chrono::milliseconds(settings_->get_int("auto_save_delay")));
        force_redraw_ = true;  // индикатор в строке состояния
    }

    // Сохранить основной документ, если можно и нужно. true — документ не изменён.
    bool auto_save_now(Clock::time_point now) {
        if (!document().is_modified()) {  // например, отменили правки до исходного текста
            auto_save_.on_saved();
            return true;
        }
        if (!path_) {  // безымянный не сохраняем никогда (нет «Save As» без спроса)
            auto_save_.on_save_failed();
            return false;
        }
        const std::filesystem::path path = *path_;
        if (!editor_->controller().preedit().empty()) {  // идёт набор IME — не мешаем
            auto_save_.postpone(now);
            return false;
        }
        // Файл изменила другая программа: не перезаписываем молча — решает пользователь.
        if (fs::modification_time(path) != disk_mtime_) {
            auto_save_.on_disk_conflict();
            set_status(std::format("Auto Save paused: {} was changed on disk by another program. Ctrl+S overwrites it",
                                   fs::to_utf8(path.filename())),
                       true);
            return false;
        }
        if (auto st = save_document(document(), path); !st) {
            auto_save_.on_save_failed();  // одно сообщение; повтор — после следующей правки
            set_status("Auto Save failed: " + st.error().message, true);
            return false;
        }
        after_save(path);
        return true;
    }

    void toggle_auto_save() {
        const bool enable = !auto_save_.enabled();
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
        if (auto_save_.enabled() != enable) {  // перекрыто, например, командной строкой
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
        if (changed("caret_blink")) editor_->set_caret_blink(settings_->get_bool("caret_blink"));
        if (changed("auto_save") || changed("auto_save_delay")) configure_auto_save();
        ui::EditorController& c = editor_->controller();
        c.set_options(editor_options_from_settings(c.document().text(), *settings_));
        if (changed("tab_size")) c.invalidate_layout();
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
        if (!path_) {
            set_status("No file name: run \"b3ed <file>\" (Save As dialog: next milestone)", true);
            return;
        }
        const std::filesystem::path path = *path_;
        // Явное сохранение — решение пользователя: перезаписывает и изменённый на диске файл.
        if (auto st = save_document(document(), path); !st) {
            set_status(st.error().message, true);
            return;
        }
        set_status(std::format("Saved {}", fs::to_utf8(path.filename())), false);
        after_save(path);
    }

    // Общее для ручного и автоматического сохранения.
    void after_save(const std::filesystem::path& path) {
        disk_mtime_ = fs::modification_time(path);
        auto_save_.on_saved();
        update_title();
        // Правим settings.json в самом b3ed — применяем сразу, не дожидаясь смены фокуса.
        std::error_code ec;
        if (options_.settings_file && std::filesystem::equivalent(path, *options_.settings_file, ec))
            reload_config(true);
    }

    Action request_quit() {
        // С автосохранением несохранённого не бывает: сохраняем и выходим (если удалось).
        if (document().is_modified() && auto_save_.enabled() && path_ && !auto_save_.conflict())
            (void)auto_save_now(Clock::now());
        if (!document().is_modified()) return Action::Quit;
        if (quit_armed_ && Clock::now() - quit_armed_at_ <= kQuitConfirmWindow) return Action::Quit;
        quit_armed_ = true;
        quit_armed_at_ = Clock::now();
        set_status("Unsaved changes. Press Ctrl+Q again to quit without saving, Ctrl+S to save", true);
        return Action::Continue;
    }

    void zoom(int dir) {
        // Масштаб — временная поправка поверх font_size (настройку не переписывает).
        zoom_ = dir == 0 ? 0.0F : std::clamp(zoom_ + static_cast<float>(dir), -10.0F, 60.0F);
        reload_font();
        layout();
        editor_->controller().reveal_primary();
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
        editor_->controller().invalidate_layout();
        palette_->input().controller().invalidate_layout();
        force_redraw_ = true;
    }

    void set_status(std::string text, bool error) {
        status_ = std::move(text);
        status_error_ = error;
        force_redraw_ = true;
    }

    void update_title() {
        const bool modified = document().is_modified();
        const std::string name = path_ ? fs::to_utf8(path_->filename()) : std::string("untitled");
        std::string title = std::format("{}{} — b3ed", modified ? "● " : "", name);
        if (title != title_) {
            title_ = std::move(title);
            window_->set_title(title_);
        }
    }

    // ---- отрисовка
    void update_status_bar() {
        const ui::EditorController& c = editor_->controller();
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
        if (auto_save_.enabled()) auto_save = auto_save_.conflict() ? "Auto Save: paused   " : "Auto Save   ";
        std::string right = std::format("{}{}{} {}   {}{}   {}   {:.1f} ms", auto_save,
                                        c.word_wrap_active() ? "Wrap   " : "", indent.use_tabs ? "Tabs:" : "Spaces:",
                                        indent.width, to_string(doc.encoding()), doc.has_bom() ? " BOM" : "",
                                        to_string(doc.line_ending()), frame_ms_);

        // Ошибка редактора (например, «нечего вставлять») важнее общего сообщения.
        const std::string& editor_error = active_editor()->last_error();
        const bool error = !editor_error.empty() || status_error_;
        layout_->status_bar().set(std::move(left), for_status_bar(editor_error.empty() ? status_ : editor_error),
                                  std::move(right), error);
    }

    void draw() {
        const auto t0 = Clock::now();
        update_status_bar();
        const ui::EditorTheme& theme = editor_->view().theme();
        renderer_->begin_frame(window_->pixel_width(), window_->pixel_height(), theme.background);
        ui::PaintContext ctx{.renderer = *renderer_, .glyphs = glyphs_, .measurer = measurer_, .theme = theme, .now = t0};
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
    std::optional<std::filesystem::path> path_;
    std::optional<std::filesystem::file_time_type> disk_mtime_;  // при последней загрузке/сохранении
    GuiOptions options_;
    float zoom_ = 0;  // Ctrl+= / Ctrl+-: поправка к font_size в логических пикселях

    commands::CommandRegistry registry_;
    ui::Keymap keymap_;
    std::optional<std::filesystem::file_time_type> keymap_mtime_;
    std::unique_ptr<ui::WidgetHost> host_;
    MainLayout* layout_ = nullptr;
    ui::EditorWidget* editor_ = nullptr;
    std::unique_ptr<ui::CommandPalette> palette_;  // показывается оверлеем
    std::optional<std::string> pending_command_;
    ui::Widget* focus_before_blur_ = nullptr;
    // Контекст привязок: активный редактор, палитра, настройки (позже — панели, язык файла).
    ui::EditorContext editor_context_{[this]() -> const ui::EditorController* { return active_editor(); }};
    ui::SettingsContext settings_context_{*settings_};
    ui::ContextChain contexts_;

    AutoSave auto_save_;
    Connection doc_changed_;
    bool editor_had_focus_ = true;
    bool quit_ = false;

    std::string title_;
    std::string status_;
    bool status_error_ = false;
    bool force_redraw_ = true;
    std::uint64_t drawn_revision_ = 0;
    std::uint64_t seen_revision_ = 0;
    Selection last_primary_;
    const ui::EditorController* last_primary_owner_ = nullptr;
    bool quit_armed_ = false;
    Clock::time_point quit_armed_at_;
    double frame_ms_ = 0;
    StartupTrace trace_;
    bool first_frame_done_ = false;
};

}  // namespace

int run_gui(const GuiOptions& options) {
    StartupTrace trace;
    auto doc = std::make_shared<Document>(kWelcome, LineEnding::LF);
    std::optional<std::filesystem::path> path;
    if (options.file) {
        path = options.file;
        std::error_code ec;
        if (std::filesystem::exists(*options.file, ec)) {
            auto loaded = load_document(*options.file);
            if (!loaded) {
                B3ED_ERROR("{}", loaded.error().message);
                return 1;
            }
            if (loaded->info.binary) B3ED_WARN("{} looks like a binary file", fs::to_utf8(*options.file));
            if (loaded->info.lossy) B3ED_WARN("{}: some bytes could not be decoded", fs::to_utf8(*options.file));
            doc = std::make_shared<Document>(std::move(loaded->document));
        } else {
            doc = std::make_shared<Document>();  // новый файл: будет создан при сохранении
        }
    }
    trace.mark("document");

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
    EditorApp app(*platform, *window, *renderer, std::move(*fonts), doc, path, settings, opts, trace);
    if (!settings_problem.empty()) app.show_error(settings_problem);
    for (const auto& d : settings.diagnostics()) B3ED_WARN("{}", d);
    if (!settings.diagnostics().empty()) app.show_error(settings.diagnostics().front());
    return app.run();
}

}  // namespace b3ed::app
