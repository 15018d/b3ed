// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <SDL3/SDL.h>

#include <array>
#include <format>
#include <memory>
#include <utility>

#include "core/assert.hpp"
#include "core/log.hpp"
#include "platform/window/window.hpp"

namespace b3ed::embedded { std::string_view application_icon() noexcept; }
namespace b3ed::platform {
namespace {

Error sdl_error(std::string_view what) { return Error{0, std::format("{}: {}", what, SDL_GetError())}; }

void set_app_icon(SDL_Window* window) {
    // Ресурс встроен: запуск из другого каталога не требует файлов рядом с бинарником.
    const auto png = embedded::application_icon();
    const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> icon(
        SDL_LoadPNG_IO(SDL_IOFromConstMem(png.data(), png.size()), true), SDL_DestroySurface);
    if (!icon) { B3ED_WARN("Cannot load application icon: {}", SDL_GetError()); return; }
    // На Wayland без xdg_toplevel_icon_v1 значок берётся из desktop-файла по app_id.
    if (!SDL_SetWindowIcon(window, icon.get())) B3ED_DEBUG("Cannot set window icon: {}", SDL_GetError());
}

Modifiers to_mods(SDL_Keymod m) noexcept {
    Modifiers r = kModNone;
    if (m & SDL_KMOD_SHIFT) r |= kModShift;
    // AltGr даёт TextInput, а не Ctrl+Alt-команду (в том числе в терминале).
    const bool altgr = (m & SDL_KMOD_MODE) || ((m & SDL_KMOD_RALT) && (m & SDL_KMOD_CTRL));
    if (!altgr && (m & SDL_KMOD_CTRL)) r |= kModCtrl;
    if (!altgr && (m & SDL_KMOD_ALT)) r |= kModAlt;
    if (m & SDL_KMOD_GUI) r |= kModSuper;
    return r;
}

KeyEvent to_key(const SDL_KeyboardEvent& k) {
    KeyEvent ev;
    ev.mods = to_mods(k.mod);
    ev.down = k.down;
    ev.repeat = k.repeat;
    switch (k.key) {
        case SDLK_RETURN:
        case SDLK_KP_ENTER: ev.key = Key::Enter; break;
        case SDLK_ESCAPE: ev.key = Key::Escape; break;
        case SDLK_BACKSPACE: ev.key = Key::Backspace; break;
        case SDLK_TAB: ev.key = Key::Tab; break;
        case SDLK_DELETE: ev.key = Key::Delete; break;
        case SDLK_INSERT: ev.key = Key::Insert; break;
        case SDLK_LEFT: ev.key = Key::Left; break;
        case SDLK_RIGHT: ev.key = Key::Right; break;
        case SDLK_UP: ev.key = Key::Up; break;
        case SDLK_DOWN: ev.key = Key::Down; break;
        case SDLK_HOME: ev.key = Key::Home; break;
        case SDLK_END: ev.key = Key::End; break;
        case SDLK_PAGEUP: ev.key = Key::PageUp; break;
        case SDLK_PAGEDOWN: ev.key = Key::PageDown; break;
        default:
            if (k.key >= SDLK_F1 && k.key <= SDLK_F12) {
                ev.key = static_cast<Key>(static_cast<int>(Key::F1) + static_cast<int>(k.key - SDLK_F1));
            } else if ((k.key & SDLK_SCANCODE_MASK) == 0 && k.key >= 0x20) {
                // Печатные клавиши: SDL keycode — это кодовая точка символа без Shift.
                ev.key = Key::Char;
                ev.ch = static_cast<char32_t>(k.key);
            }
            break;
    }
    return ev;
}

// Логические координаты окна → физические пиксели.
float density(SDL_WindowID id) noexcept {
    SDL_Window* w = SDL_GetWindowFromID(id);
    const float d = w ? SDL_GetWindowPixelDensity(w) : 1.0F;
    return d > 0 ? d : 1.0F;
}

ResizeEvent resize_event(SDL_WindowID id) {
    ResizeEvent ev;
    if (SDL_Window* w = SDL_GetWindowFromID(id)) {
        SDL_GetWindowSizeInPixels(w, &ev.width, &ev.height);
        ev.scale = SDL_GetWindowDisplayScale(w);
        if (ev.scale <= 0) ev.scale = 1.0F;
    }
    return ev;
}

std::optional<MouseButton> to_button(Uint8 b) noexcept {
    switch (b) {
        case SDL_BUTTON_LEFT: return MouseButton::Left;
        case SDL_BUTTON_MIDDLE: return MouseButton::Middle;
        case SDL_BUTTON_RIGHT: return MouseButton::Right;
        case SDL_BUTTON_X1: return MouseButton::X1;
        case SDL_BUTTON_X2: return MouseButton::X2;
        default: return std::nullopt;
    }
}

// Результат файлового диалога: SDL зовёт колбэк (возможно, из другого потока) — кладём
// событие в очередь, указатель на данные — в user.data1, владение забирает translate.
struct DialogContext {
    std::uint64_t id;
    Uint32 event_type;
};

void SDLCALL dialog_callback(void* userdata, const char* const* files, int /*filter*/) {
    std::unique_ptr<DialogContext> ctx(static_cast<DialogContext*>(userdata));
    auto result = std::make_unique<FileDialogEvent>();
    result->id = ctx->id;
    if (!files) {
        result->error = SDL_GetError();
        if (result->error.empty()) result->error = "file dialog is not available";
    } else {
        for (; *files; ++files) result->paths.emplace_back(*files);
    }
    SDL_Event e{};
    e.type = ctx->event_type;
    e.user.data1 = result.get();
    if (!SDL_PushEvent(&e)) return;  // очередь не приняла — result освободится здесь
    [[maybe_unused]] const FileDialogEvent* owned_by_queue = result.release();  // освободит translate()
}

std::optional<Event> translate(const SDL_Event& e, Uint32 wake_type) {
    if (e.type == wake_type) return WakeEvent{};
    if (e.type == wake_type + 1) {
        std::unique_ptr<FileDialogEvent> result(static_cast<FileDialogEvent*>(e.user.data1));
        return std::move(*result);
    }
    switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: return CloseRequestEvent{};
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: return resize_event(e.window.windowID);
        case SDL_EVENT_WINDOW_EXPOSED: return ExposeEvent{};
        case SDL_EVENT_WINDOW_FOCUS_GAINED: return FocusEvent{true};
        case SDL_EVENT_WINDOW_FOCUS_LOST: return FocusEvent{false};
        case SDL_EVENT_WINDOW_MOUSE_LEAVE: return MouseLeaveEvent{};
        case SDL_EVENT_DROP_FILE: return DropFileEvent{e.drop.data ? e.drop.data : ""};
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: return to_key(e.key);
        case SDL_EVENT_TEXT_INPUT: return TextInputEvent{e.text.text ? e.text.text : ""};
        case SDL_EVENT_TEXT_EDITING:
            return TextEditingEvent{e.edit.text ? e.edit.text : "", static_cast<int>(e.edit.start)};
        case SDL_EVENT_MOUSE_MOTION: {
            const float d = density(e.motion.windowID);
            return MouseMoveEvent{e.motion.x * d, e.motion.y * d, to_mods(SDL_GetModState()),
                                  (e.motion.state & SDL_BUTTON_LMASK) != 0};
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            const auto button = to_button(e.button.button);
            if (!button) return std::nullopt;
            const float d = density(e.button.windowID);
            return MouseButtonEvent{e.button.x * d, e.button.y * d, *button, e.button.clicks,
                                    to_mods(SDL_GetModState()), e.button.down};
        }
        case SDL_EVENT_MOUSE_WHEEL: {
            const float flip = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0F : 1.0F;
            const float d = density(e.wheel.windowID);
            return WheelEvent{e.wheel.x * flip, e.wheel.y * flip, e.wheel.mouse_x * d,
                              e.wheel.mouse_y * d, to_mods(SDL_GetModState())};
        }
        default: return std::nullopt;
    }
}

std::string take_sdl_string(char* s) {
    std::string out = s ? s : "";
    SDL_free(s);
    return out;
}

}  // namespace

// ----------------------------------------------------------------------- Window

struct Window::Impl {
    SDL_Window* window = nullptr;
    SDL_GLContext gl = nullptr;
    std::array<SDL_Cursor*, 2> cursors{};
    std::array<bool, 2> cursor_attempted{};

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    ~Impl() {
        for (SDL_Cursor* cursor : cursors) {
            if (!cursor) continue;
            if (SDL_GetCursor() == cursor) SDL_SetCursor(SDL_GetDefaultCursor());
            SDL_DestroyCursor(cursor);
        }
        if (gl) SDL_GL_DestroyContext(gl);
        if (window) SDL_DestroyWindow(window);
    }
};

Window::Window(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
Window::Window(Window&&) noexcept = default;
Window& Window::operator=(Window&&) noexcept = default;
Window::~Window() = default;

int Window::pixel_width() const noexcept {
    int w = 0;
    SDL_GetWindowSizeInPixels(impl_->window, &w, nullptr);
    return w;
}

int Window::pixel_height() const noexcept {
    int h = 0;
    SDL_GetWindowSizeInPixels(impl_->window, nullptr, &h);
    return h;
}

float Window::display_scale() const noexcept {
    const float s = SDL_GetWindowDisplayScale(impl_->window);
    return s > 0 ? s : 1.0F;
}

void Window::set_title(std::string_view title) { SDL_SetWindowTitle(impl_->window, std::string(title).c_str()); }

void Window::set_mouse_cursor(MouseCursor cursor) {
    if (!impl_) return;
    SDL_Cursor* selected = SDL_GetDefaultCursor();
    if (cursor != MouseCursor::Arrow) {
        const bool horizontal = cursor == MouseCursor::ResizeHorizontal;
        const std::size_t index = horizontal ? 0 : 1;
        // Лениво и однократно: неподдерживаемая форма оставляет обычную стрелку.
        if (!impl_->cursor_attempted[index]) {
            impl_->cursor_attempted[index] = true;
            impl_->cursors[index] = SDL_CreateSystemCursor(
                horizontal ? SDL_SYSTEM_CURSOR_EW_RESIZE : SDL_SYSTEM_CURSOR_NS_RESIZE);
        }
        if (impl_->cursors[index]) selected = impl_->cursors[index];
    }
    if (selected && SDL_GetCursor() != selected) SDL_SetCursor(selected);
}

void Window::swap_buffers() { SDL_GL_SwapWindow(impl_->window); }

void Window::start_text_input() { SDL_StartTextInput(impl_->window); }
void Window::stop_text_input() { SDL_StopTextInput(impl_->window); }

void Window::set_text_input_area(int x, int y, int w, int h) {
    const float d = SDL_GetWindowPixelDensity(impl_->window);
    const float inv = d > 0 ? 1.0F / d : 1.0F;
    const SDL_Rect r{static_cast<int>(static_cast<float>(x) * inv), static_cast<int>(static_cast<float>(y) * inv),
                     static_cast<int>(static_cast<float>(w) * inv), static_cast<int>(static_cast<float>(h) * inv)};
    SDL_SetTextInputArea(impl_->window, &r, 0);
}

void* Window::gl_proc_address(const char* name) noexcept {
    // SDL_FunctionPointer → void*: допустимо по POSIX.
    return reinterpret_cast<void*>(SDL_GL_GetProcAddress(name));
}

// --------------------------------------------------------------------- Platform

Result<Platform> Platform::init() {
    SDL_SetAppMetadata("b3ed", B3ED_VERSION, "org.b3ed.editor");
    if (!SDL_Init(SDL_INIT_VIDEO)) return sdl_error("cannot initialize video");
    Platform p;
    p.active_ = true;
    p.wake_event_type_ = SDL_RegisterEvents(2);  // пробуждение и результат файлового диалога
    if (p.wake_event_type_ == 0) return sdl_error("cannot register wake event");
    return p;
}

Platform::Platform(Platform&& o) noexcept
    : active_(std::exchange(o.active_, false)), wake_event_type_(o.wake_event_type_) {}

Platform& Platform::operator=(Platform&& o) noexcept {
    if (this != &o) {
        if (active_) SDL_Quit();
        active_ = std::exchange(o.active_, false);
        wake_event_type_ = o.wake_event_type_;
    }
    return *this;
}

Platform::~Platform() {
    if (active_) SDL_Quit();
}

// Методы ниже меняют глобальное состояние SDL (окна, очередь событий, буфер обмена),
// а не поля объекта, — const здесь вводил бы в заблуждение.
// NOLINTBEGIN(readability-make-member-function-const)
Result<Window> Platform::create_window(const WindowOptions& options) {
    B3ED_VERIFY_MSG(active_, "Platform is not initialized (moved-from?)");
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);

    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (!options.visible) flags |= SDL_WINDOW_HIDDEN;

    auto impl = std::make_unique<Window::Impl>();
    impl->window = SDL_CreateWindow(options.title.c_str(), options.width, options.height, flags);
    if (!impl->window) return sdl_error("cannot create window");
    set_app_icon(impl->window);
    // Wayland: размер окна — в логических единицах, SDL сам умножит на плотность
    // пикселей. X11: размер — в пикселях, а масштаб экрана — лишь подсказка.
    // Добираем разницу, чтобы окно на экране со 200% было вдвое больше в пикселях.
    const float density = SDL_GetWindowPixelDensity(impl->window);
    const float scale = SDL_GetWindowDisplayScale(impl->window);
    if (density > 0 && scale / density > 1.01F) {
        const float f = scale / density;
        SDL_SetWindowSize(impl->window, static_cast<int>(static_cast<float>(options.width) * f),
                          static_cast<int>(static_cast<float>(options.height) * f));
        SDL_SyncWindow(impl->window);  // X11 меняет размер асинхронно — дождёмся
    }
    impl->gl = SDL_GL_CreateContext(impl->window);
    if (!impl->gl) return sdl_error("cannot create OpenGL 3.3 core context");
    if (!SDL_GL_MakeCurrent(impl->window, impl->gl)) return sdl_error("cannot activate OpenGL context");
    if (options.vsync) {
        // Адаптивная синхронизация (-1), если есть; иначе обычная.
        if (!SDL_GL_SetSwapInterval(-1)) SDL_GL_SetSwapInterval(1);
    } else {
        SDL_GL_SetSwapInterval(0);
    }
    return Window(std::move(impl));
}

std::optional<Event> Platform::wait_event(std::optional<std::chrono::milliseconds> timeout) {
    B3ED_ASSERT(active_);
    using Clock = std::chrono::steady_clock;
    const auto deadline = timeout ? std::optional(Clock::now() + *timeout) : std::nullopt;
    for (;;) {
        SDL_Event e;
        bool got = false;
        if (!deadline) {
            got = SDL_WaitEvent(&e);
        } else {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(*deadline - Clock::now());
            if (left.count() <= 0) return std::nullopt;
            got = SDL_WaitEventTimeout(&e, static_cast<Sint32>(left.count()));
        }
        if (!got) {
            if (deadline) return std::nullopt;
            continue;  // ошибка ожидания без таймаута — пробуем снова
        }
        if (auto ev = translate(e, wake_event_type_)) return ev;
        // Неинтересное событие (например, движение мыши вне окна) — ждём дальше.
    }
}

std::optional<Event> Platform::poll_event() {
    B3ED_ASSERT(active_);
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (auto ev = translate(e, wake_event_type_)) return ev;
    }
    return std::nullopt;
}

void Platform::wake() noexcept {
    B3ED_ASSERT(active_);
    SDL_Event e{};
    e.type = wake_event_type_;
    SDL_PushEvent(&e);  // потокобезопасно по документации SDL
}

void Platform::show_file_dialog(const Window& parent, const FileDialogRequest& request) {
    B3ED_ASSERT(active_);
    auto* ctx = new DialogContext{request.id, wake_event_type_ + 1};  // NOLINT(cppcoreguidelines-owning-memory): освобождает колбэк
    const char* location = request.default_location.empty() ? nullptr : request.default_location.c_str();
    SDL_Window* w = parent.impl_->window;
    switch (request.kind) {
        case FileDialogKind::kOpenFile:
            SDL_ShowOpenFileDialog(dialog_callback, ctx, w, nullptr, 0, location, request.allow_many);
            break;
        case FileDialogKind::kOpenFolder:
            SDL_ShowOpenFolderDialog(dialog_callback, ctx, w, location, false);
            break;
        case FileDialogKind::kSaveFile:
            SDL_ShowSaveFileDialog(dialog_callback, ctx, w, nullptr, 0, location);
            break;
    }
}

std::string Platform::clipboard_text() const {
    B3ED_ASSERT(active_);
    return take_sdl_string(SDL_GetClipboardText());
}

void Platform::set_clipboard_text(std::string_view text) {
    B3ED_ASSERT(active_);
    SDL_SetClipboardText(std::string(text).c_str());
}

std::string Platform::primary_selection_text() const {
    B3ED_ASSERT(active_);
    return take_sdl_string(SDL_GetPrimarySelectionText());
}

void Platform::set_primary_selection_text(std::string_view text) {
    B3ED_ASSERT(active_);
    SDL_SetPrimarySelectionText(std::string(text).c_str());
}

// NOLINTEND(readability-make-member-function-const)

std::string Platform::video_driver() const {
    B3ED_ASSERT(active_);
    const char* d = SDL_GetCurrentVideoDriver();
    return d ? d : "";
}

}  // namespace b3ed::platform
