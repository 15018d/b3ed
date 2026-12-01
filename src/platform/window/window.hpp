// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Окно, OpenGL-контекст и события ввода.
//
// Это единственное место, где программа видит SDL: наружу отдаются собственные
// типы событий, поэтому UI и рендер не зависят от оконной библиотеки.
//
// Координаты всех событий и размеров — в физических пикселях (как и у рендера).
// display_scale() — во сколько раз интерфейс крупнее «логического» (HiDPI, настройки ОС).
//
// Потоки: всё, кроме Platform::wake(), вызывается только из UI-потока.

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "core/result.hpp"

namespace b3ed::platform {

// ------------------------------------------------------------------- события

enum class Key : std::uint8_t {
    Unknown,
    Char,  // печатная клавиша: см. KeyEvent::ch
    Enter,
    Escape,
    Backspace,
    Tab,
    Delete,
    Insert,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    PageUp,
    PageDown,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
};

// Битовая маска модификаторов.
using Modifiers = std::uint8_t;
inline constexpr Modifiers kModNone = 0;
inline constexpr Modifiers kModShift = 1U << 0U;
inline constexpr Modifiers kModCtrl = 1U << 1U;
inline constexpr Modifiers kModAlt = 1U << 2U;
inline constexpr Modifiers kModSuper = 1U << 3U;  // Win / Cmd

// Нажатие клавиши — для сочетаний и управляющих клавиш. Набираемый текст
// приходит отдельно (TextInputEvent): он учитывает раскладку, Shift, IME, dead keys.
struct KeyEvent {
    Key key = Key::Unknown;
    // Для Key::Char: символ клавиши без Shift. Для нелатинских раскладок — латинская
    // буква той же клавиши (Ctrl+C работает и в раскладке «йцукен»).
    char32_t ch = 0;
    Modifiers mods = kModNone;
    bool down = true;
    bool repeat = false;
};

struct TextInputEvent {
    std::string text;  // UTF-8, уже готовый к вставке
};

// Незавершённый ввод IME (композиция). Пустой text — композиция закончена/отменена.
struct TextEditingEvent {
    std::string text;
    int cursor = 0;  // позиция курсора внутри композиции (в символах)
};

// Системная форма указателя; SDL-типы остаются внутри платформенного слоя.
enum class MouseCursor : std::uint8_t { Arrow, ResizeHorizontal, ResizeVertical };

enum class MouseButton : std::uint8_t { Left, Middle, Right, X1, X2 };

struct MouseButtonEvent {
    float x = 0;
    float y = 0;
    MouseButton button = MouseButton::Left;
    int clicks = 1;  // 2 — двойной клик, 3 — тройной
    Modifiers mods = kModNone;
    bool down = true;
};

struct MouseMoveEvent {
    float x = 0;
    float y = 0;
    Modifiers mods = kModNone;
    bool left_down = false;
};

// Прокрутка: в «строках» (для колеса — шаги, для тачпада — дробные значения).
// Положительный dy — от пользователя (прокрутка вверх по тексту).
struct WheelEvent {
    float dx = 0;
    float dy = 0;
    float x = 0;  // позиция мыши
    float y = 0;
    Modifiers mods = kModNone;
};

struct ResizeEvent {
    int width = 0;  // пиксели
    int height = 0;
    float scale = 1.0F;
};

struct ExposeEvent {};        // нужно перерисовать
struct FocusEvent { bool gained = true; };
struct CloseRequestEvent {};  // пользователь закрывает окно (можно спросить про несохранённое)
struct WakeEvent {};          // Platform::wake() из другого потока
struct MouseLeaveEvent {};    // указатель ушёл из окна (снять подсветку наведения)
struct DropFileEvent {        // файл перетащили в окно
    std::string path;         // UTF-8
};
// Результат системного файлового диалога (Platform::show_file_dialog).
struct FileDialogEvent {
    std::uint64_t id = 0;
    std::vector<std::string> paths;  // UTF-8; пусто — отменён или ошибка
    std::string error;               // диалог недоступен (нет портала и т. п.)
};

using Event = std::variant<KeyEvent, TextInputEvent, TextEditingEvent, MouseButtonEvent,
                           MouseMoveEvent, WheelEvent, ResizeEvent, ExposeEvent, FocusEvent,
                           CloseRequestEvent, WakeEvent, MouseLeaveEvent, DropFileEvent, FileDialogEvent>;

enum class FileDialogKind : std::uint8_t { kOpenFile, kOpenFolder, kSaveFile };

// NOLINTBEGIN(readability-redundant-member-init): явные «= {}» нужны GCC для designated init
struct FileDialogRequest {
    FileDialogKind kind = FileDialogKind::kOpenFile;
    std::uint64_t id = 0;               // вернётся в FileDialogEvent
    std::string default_location = {};  // UTF-8: каталог или предлагаемый файл
    bool allow_many = false;            // несколько файлов (kOpenFile)
};
// NOLINTEND(readability-redundant-member-init)

// --------------------------------------------------------------------- окно

struct WindowOptions {
    std::string title = "b3ed";
    int width = 1200;  // логические единицы (умножаются на масштаб экрана)
    int height = 800;
    bool visible = true;
    bool vsync = true;
};

class Window {
public:
    Window(Window&& other) noexcept;
    Window& operator=(Window&& other) noexcept;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    ~Window();

    int pixel_width() const noexcept;
    int pixel_height() const noexcept;
    float display_scale() const noexcept;

    void set_title(std::string_view title);
    void set_mouse_cursor(MouseCursor cursor);
    void swap_buffers();

    // Ввод текста (включает IME). Прямоугольник — где сейчас каретка, чтобы окно
    // кандидатов IME появилось рядом с ней (пиксели).
    void start_text_input();
    void stop_text_input();
    void set_text_input_area(int x, int y, int w, int h);

    // Адрес функции OpenGL текущего контекста (для загрузчика в render/gl).
    static void* gl_proc_address(const char* name) noexcept;

    struct Impl;

private:
    friend class Platform;
    explicit Window(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

// Платформа: инициализация оконной системы, очередь событий, буфер обмена.
// Ровно один экземпляр на процесс.
class Platform {
public:
    static Result<Platform> init();

    Platform(Platform&& other) noexcept;
    Platform& operator=(Platform&& other) noexcept;
    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;
    ~Platform();

    // Окно с OpenGL 3.3 core-контекстом (текущим после создания).
    Result<Window> create_window(const WindowOptions& options);

    // Ждать событие не дольше timeout (nullopt — бесконечно). Пустой результат — таймаут.
    std::optional<Event> wait_event(std::optional<std::chrono::milliseconds> timeout = std::nullopt);
    std::optional<Event> poll_event();

    // Разбудить wait_event (порождает WakeEvent). Потокобезопасно.
    void wake() noexcept;

    // Системный диалог выбора файла/папки (асинхронно, окно не блокируется): результат —
    // FileDialogEvent с тем же id. Использует xdg-desktop-portal (или zenity).
    // Недоступен — событие с error (вызывающий покажет встроенный диалог).
    void show_file_dialog(const Window& parent, const FileDialogRequest& request);

    std::string clipboard_text() const;
    void set_clipboard_text(std::string_view text);
    // X11/Wayland: «первичное выделение» (вставка средней кнопкой мыши).
    std::string primary_selection_text() const;
    void set_primary_selection_text(std::string_view text);

    // Имя видеодрайвера ("wayland", "x11", ...) — для диагностики.
    std::string video_driver() const;

private:
    Platform() = default;
    bool active_ = false;
    std::uint32_t wake_event_type_ = 0;  // +1 — результат файлового диалога
};

}  // namespace b3ed::platform
