// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Приложение: одно окно с одним редактором (веха M1 «Блокнот»).
// Сшивает платформу (окно, события, буфер обмена), кеймап, контроллер и отрисовку.
// Многооконность, вкладки и сплиты — фаза 4.

#include "app/gui_app.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <memory>
#include <string>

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
#include "ui/editor_controller.hpp"
#include "ui/editor_view.hpp"
#include "ui/font_measurer.hpp"
#include "ui/keymap.hpp"
#include "workspace/document_file.hpp"

namespace b3ed::app {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto kBlinkInterval = 530ms;
constexpr auto kBlinkStopAfter = 30s;  // дальше каретка горит постоянно — процессор спит
constexpr auto kQuitConfirmWindow = 3s;
constexpr auto kAutoscrollTick = 16ms;  // ~60 Гц, пока мышь протягивает выделение за краем
constexpr std::size_t kMaxPrimarySelection = std::size_t{1} << 20;

constexpr std::string_view kWelcome =
    "b3ed — be free editor\n"
    "\n"
    "Usage: b3ed [file] [--font <name|path>] [--font-size <px>]\n"
    "\n"
    "Ctrl+S save · Ctrl+Z / Ctrl+Shift+Z undo / redo · Ctrl+D next occurrence\n"
    "Ctrl+Alt+Up/Down add cursor · Ctrl+L line · Ctrl+Shift+K delete line\n"
    "Ctrl+= / Ctrl+- zoom · Ctrl+Q quit\n";

// Буфер обмена ОС для контроллера.
class PlatformClipboard final : public ui::Clipboard {
public:
    explicit PlatformClipboard(platform::Platform& p) noexcept : platform_(&p) {}
    std::string text() override { return platform_->clipboard_text(); }
    void set_text(std::string_view text) override { platform_->set_clipboard_text(text); }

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
              render::FontSet fonts, std::shared_ptr<Document> doc, std::optional<std::filesystem::path> path,
              const ui::EditorOptions& editor_options, GuiOptions options, StartupTrace trace)
        : platform_(&platform),
          window_(&window),
          renderer_(&renderer),
          glyphs_(renderer),
          fonts_(std::move(fonts)),
          measurer_(fonts_, editor_options.indent.width),
          clipboard_(platform),
          path_(std::move(path)),
          options_(std::move(options)),
          font_size_(options_.font_size),
          controller_(std::move(doc), measurer_, clipboard_, editor_options),
          view_(controller_, measurer_, glyphs_),
          keymap_(ui::default_keymap()),
          trace_(trace) {
        layout();
        controller_.scroll_to(0, options_.scroll_lines * measurer_.line_height());
        for (const std::string& cmd : options_.exec) run_command(cmd);
        window_->start_text_input();
        update_title();
    }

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
            if (!ev) on_tick();
            while (ev) {
                if (handle(*ev) == Action::Quit) return 0;
                ev = platform_->poll_event();  // разбираем всю очередь перед отрисовкой
            }
            after_events();
        }
    }

private:
    enum class Action { Continue, Quit };

    // ---- геометрия
    float status_height() const { return std::round(measurer_.line_height() * 1.25F); }
    void layout() {
        const auto w = static_cast<float>(window_->pixel_width());
        const auto h = static_cast<float>(window_->pixel_height());
        view_.set_bounds({0, 0, w, std::max(0.0F, h - status_height())});
    }

    // ---- события
    Action handle(const platform::Event& ev) {
        using namespace platform;
        mark_activity_if_input(ev);
        if (std::holds_alternative<CloseRequestEvent>(ev)) return request_quit();
        if (const auto* r = std::get_if<ResizeEvent>(&ev)) {
            if (std::abs((r->scale * font_size_) - fonts_.size_px()) > 0.01F) reload_font();
            layout();
            force_redraw_ = true;
            return Action::Continue;
        }
        if (std::holds_alternative<ExposeEvent>(ev)) {
            force_redraw_ = true;
            return Action::Continue;
        }
        if (const auto* f = std::get_if<FocusEvent>(&ev)) {
            focused_ = f->gained;
            force_redraw_ = true;
            return Action::Continue;
        }
        if (const auto* k = std::get_if<KeyEvent>(&ev)) return on_key(*k);
        if (const auto* t = std::get_if<TextInputEvent>(&ev)) {
            controller_.type(t->text);
            return Action::Continue;
        }
        if (const auto* e = std::get_if<TextEditingEvent>(&ev)) {
            controller_.set_preedit(e->text, e->cursor);
            return Action::Continue;
        }
        if (const auto* m = std::get_if<MouseButtonEvent>(&ev)) {
            on_mouse_button(*m);
            return Action::Continue;
        }
        if (const auto* m = std::get_if<MouseMoveEvent>(&ev)) {
            if (m->left_down && controller_.dragging()) {
                const auto [x, y] = view_.to_text(m->x, m->y);
                drag_point_ = {x, y};
                controller_.mouse_drag(x, y);
                const render::Rect area = view_.text_area();
                autoscrolling_ = x < 0 || y < 0 || x > area.w || y > area.h;
                last_autoscroll_ = Clock::now();
            }
            return Action::Continue;
        }
        if (const auto* w = std::get_if<WheelEvent>(&ev)) {
            const float step = 3 * measurer_.line_height();
            if ((w->mods & kModShift) != 0) {  // Shift+колесо — горизонтальная прокрутка
                controller_.scroll_by(-w->dy * step, 0);
            } else {
                controller_.scroll_by(-w->dx * step, -w->dy * step);
            }
        }
        return Action::Continue;
    }

    Action on_key(const platform::KeyEvent& k) {
        const auto command = keymap_.lookup(k);
        if (!command) return Action::Continue;
        return run_command(*command);
    }

    // Выполнить команду по имени (из кеймапа, --exec; позже — палитра команд и плагины).
    Action run_command(std::string_view command) {
        if (command.starts_with("type:")) {
            controller_.type(command.substr(5));
            return Action::Continue;
        }
        if (command.starts_with("editor.")) {
            if (const auto cmd = ui::editor_command_from_name(command)) {
                controller_.execute(*cmd);
            } else {
                set_status(std::format("unknown command: {}", command), true);
            }
            return Action::Continue;
        }
        if (command == "app.save") save();
        else if (command == "app.quit") return request_quit();
        else if (command == "app.zoom_in") zoom(1);
        else if (command == "app.zoom_out") zoom(-1);
        else if (command == "app.zoom_reset") zoom(0);
        else set_status(std::format("unknown command: {}", command), true);
        return Action::Continue;
    }

    void on_mouse_button(const platform::MouseButtonEvent& m) {
        if (!view_.contains(m.x, m.y) && m.down) return;
        const auto [x, y] = view_.to_text(m.x, m.y);
        if (m.button == platform::MouseButton::Left) {
            if (m.down) {
                controller_.mouse_down(x, y, m.clicks, m.mods);
            } else {
                controller_.mouse_up();
                autoscrolling_ = false;
            }
        } else if (m.button == platform::MouseButton::Middle && m.down) {
            // X11/Wayland: средняя кнопка вставляет «первичное выделение» в точку клика.
            const std::string text = platform_->primary_selection_text();
            if (!text.empty()) {
                controller_.mouse_down(x, y, 1, platform::kModNone);
                controller_.mouse_up();
                controller_.type(text);
            }
        }
    }

    void mark_activity_if_input(const platform::Event& ev) {
        if (std::holds_alternative<platform::KeyEvent>(ev) || std::holds_alternative<platform::TextInputEvent>(ev) ||
            std::holds_alternative<platform::MouseButtonEvent>(ev))
            last_activity_ = Clock::now();
    }

    // После пачки событий: заголовок, область IME, primary selection.
    void after_events() {
        pump_autoscroll();
        if (controller_.revision() == seen_revision_) return;
        update_title();
        const auto c = controller_.primary_caret_rect();
        const render::Rect area = view_.text_area();
        window_->set_text_input_area(static_cast<int>(area.x + c.x), static_cast<int>(area.y + c.y),
                                     static_cast<int>(c.w), static_cast<int>(c.h));
        // Выделенный текст становится «первичным выделением» (поведение X11).
        const Selection& p = controller_.selections().primary();
        if (!p.empty() && p.length() <= kMaxPrimarySelection && p != last_primary_) {
            platform_->set_primary_selection_text(controller_.document().text().substr(p.start(), p.length()));
            last_primary_ = p;
        }
    }

    // ---- мигание каретки
    bool blinking() const { return focused_ && Clock::now() - last_activity_ < kBlinkStopAfter; }
    bool caret_visible() const {
        if (!blinking()) return true;
        return ((Clock::now() - last_activity_) / kBlinkInterval) % 2 == 0;
    }
    std::optional<std::chrono::milliseconds> next_timeout() const {
        if (autoscrolling_) return kAutoscrollTick;
        if (quit_armed_) return std::chrono::duration_cast<std::chrono::milliseconds>(kQuitConfirmWindow);
        if (!blinking()) return std::nullopt;  // спим до события
        const auto since = Clock::now() - last_activity_;
        const auto next = ((since / kBlinkInterval) + 1) * kBlinkInterval;
        return std::chrono::duration_cast<std::chrono::milliseconds>(next - since) + 1ms;
    }
    // Шаг автопрокрутки, если подошло время. Вызывается и по таймеру, и после пачки
    // событий: пока мышь двигается, таймаут ожидания может вообще не наступать.
    void pump_autoscroll() {
        if (!autoscrolling_) return;
        const auto now = Clock::now();
        if (now - last_autoscroll_ < kAutoscrollTick) return;
        const float dt = std::chrono::duration<float>(now - last_autoscroll_).count();
        last_autoscroll_ = now;
        autoscrolling_ = controller_.drag_autoscroll(drag_point_.first, drag_point_.second, dt);
    }

    void on_tick() {
        pump_autoscroll();
        if (quit_armed_ && Clock::now() - quit_armed_at_ > kQuitConfirmWindow) {
            quit_armed_ = false;
            status_.clear();
            force_redraw_ = true;
        }
    }
    bool needs_redraw() {
        const bool caret = caret_visible();
        const bool dirty = force_redraw_ || controller_.revision() != drawn_revision_ || caret != drawn_caret_;
        drawn_caret_ = caret;
        return dirty;
    }

    // ---- команды приложения
    void save() {
        if (!path_) {
            set_status("No file name: run \"b3ed <file>\" (Save As dialog: phase 4)", true);
            return;
        }
        if (auto st = save_document(*controller_.document_ptr(), *path_); !st) {
            set_status(st.error().message, true);
            return;
        }
        set_status(std::format("Saved {}", fs::to_utf8(path_->filename())), false);
        update_title();
    }

    Action request_quit() {
        if (!controller_.document().is_modified()) return Action::Quit;
        if (quit_armed_ && Clock::now() - quit_armed_at_ <= kQuitConfirmWindow) return Action::Quit;
        quit_armed_ = true;
        quit_armed_at_ = Clock::now();
        set_status("Unsaved changes. Press Ctrl+Q again to quit without saving, Ctrl+S to save", true);
        return Action::Continue;
    }

    void zoom(int dir) {
        font_size_ = dir == 0 ? options_.font_size : std::clamp(font_size_ + static_cast<float>(dir), 6.0F, 72.0F);
        reload_font();
        layout();
        controller_.reveal_primary();
    }

    void reload_font() {
        auto fonts = render::FontSet::load(options_.font, font_size_ * window_->display_scale());
        if (!fonts) {
            set_status(fonts.error().message, true);
            return;
        }
        fonts_ = std::move(*fonts);
        measurer_.set_fonts(fonts_);
        controller_.invalidate_layout();  // ширина символов изменилась — перенос и пределы прокрутки тоже
        force_redraw_ = true;
    }

    void set_status(std::string text, bool error) {
        status_ = std::move(text);
        status_error_ = error;
        force_redraw_ = true;
    }

    void update_title() {
        const bool modified = controller_.document().is_modified();
        const std::string name = path_ ? fs::to_utf8(path_->filename()) : std::string("untitled");
        std::string title = std::format("{}{} — b3ed", modified ? "● " : "", name);
        if (title != title_) {
            title_ = std::move(title);
            window_->set_title(title_);
        }
        seen_revision_ = controller_.revision();
    }

    // ---- отрисовка
    void draw() {
        const auto t0 = Clock::now();
        const int w = window_->pixel_width();
        const int h = window_->pixel_height();
        renderer_->begin_frame(w, h, view_.theme().background);
        view_.paint(*renderer_, caret_visible());
        draw_status(static_cast<float>(w), static_cast<float>(h));
        renderer_->end_frame();
        drawn_revision_ = controller_.revision();
        force_redraw_ = false;
        frame_ms_ = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    }

    void draw_status(float w, float h) {
        const ui::EditorTheme& theme = view_.theme();
        const float sh = status_height();
        const float top = h - sh;
        renderer_->fill_rect({0, top, w, sh}, theme.status_background);

        const Document& doc = controller_.document();
        const TextSnapshot& text = doc.text();
        const Selection& p = controller_.selections().primary();
        const std::size_t line = text.line_of_offset(p.head);
        // Колонка — визуальная (табы раскрыты), как в Sublime/VS Code.
        const std::string before = text.substr(text.line_start(line), p.head - text.line_start(line));
        const auto col = static_cast<std::size_t>(std::lround(measurer_.layout(before).width / measurer_.cell_width())) + 1;
        const IndentStyle& indent = controller_.options().indent;

        std::string left = std::format("Ln {}, Col {}", line + 1, col);
        if (controller_.selections().size() > 1) left += std::format("   {} cursors", controller_.selections().size());
        if (!p.empty()) left += std::format("   ({} selected)", p.length());
        const std::string right =
            std::format("{}{} {}   {}{}   {}   {:.1f} ms", controller_.word_wrap_active() ? "Wrap   " : "",
                        indent.use_tabs ? "Tabs:" : "Spaces:", indent.width,
                        to_string(doc.encoding()), doc.has_bom() ? " BOM" : "", to_string(doc.line_ending()), frame_ms_);

        const render::Font& font = fonts_.primary();
        const render::FontMetrics& m = font.metrics();
        const float baseline = top + std::round(((sh - (m.ascent + m.descent)) / 2) + m.ascent);
        glyphs_.draw_text(font, left, m.cell_width, baseline, theme.status_text);
        const bool controller_error = !controller_.last_error().empty();
        const std::string& msg = controller_error ? controller_.last_error() : status_;
        if (!msg.empty()) {
            glyphs_.draw_text(font, msg, m.cell_width * 30, baseline,
                              controller_error || status_error_ ? theme.status_error : theme.status_text);
        }
        const float right_w = static_cast<float>(utf8::length(right)) * m.cell_width;
        glyphs_.draw_text(font, right, w - right_w - m.cell_width, baseline, theme.status_text);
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
    ui::FontMeasurer measurer_;
    PlatformClipboard clipboard_;
    std::optional<std::filesystem::path> path_;
    GuiOptions options_;
    float font_size_;
    ui::EditorController controller_;
    ui::EditorView view_;
    ui::Keymap keymap_;

    std::string title_;
    std::string status_;
    bool status_error_ = false;
    bool focused_ = true;
    bool force_redraw_ = true;
    bool drawn_caret_ = true;
    std::uint64_t drawn_revision_ = 0;
    std::uint64_t seen_revision_ = 0;
    Selection last_primary_;
    Clock::time_point last_activity_ = Clock::now();
    bool quit_armed_ = false;
    Clock::time_point quit_armed_at_;
    bool autoscrolling_ = false;
    std::pair<float, float> drag_point_{0, 0};
    Clock::time_point last_autoscroll_;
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
    const ui::EditorOptions editor_options{
        .indent = detect_indentation(doc->text(), {.use_tabs = false, .width = 4})};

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
    renderer->set_text_contrast(options.text_contrast);
    auto fonts = render::FontSet::load(options.font, options.font_size * window->display_scale());
    if (!fonts) {
        B3ED_ERROR("{}", fonts.error().message);
        return 1;
    }
    trace.mark("font");
    EditorApp app(*platform, *window, *renderer, std::move(*fonts), std::move(doc), path, editor_options, options, trace);
    return app.run();
}

}  // namespace b3ed::app
