// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// VT-сетка без UI. Модель используется под мьютексом фоновой сессии; Frame и Row
// неизменяемы и могут жить на UI-потоке. Приложение терминала не получает доступа
// к буферам редактора, буферу обмена, заголовку окна или запуску команд приложения.
#include <array>
#include <compare>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace b3ed::terminal {
struct Palette {
    std::uint32_t foreground = 0xBCBEC4;
    std::uint32_t background = 0x1E1F22;
    std::array<std::uint32_t, 16> ansi = {
        0x000000, 0xCD0000, 0x00CD00, 0xCDCD00, 0x0000EE, 0xCD00CD, 0x00CDCD, 0xE5E5E5,
        0x7F7F7F, 0xFF0000, 0x00FF00, 0xFFFF00, 0x5C5CFF, 0xFF00FF, 0x00FFFF, 0xFFFFFF,
    };
    friend bool operator==(const Palette&, const Palette&) = default;
};
struct Cell {
    std::array<char32_t, 6> chars{};
    std::uint32_t foreground = 0xBCBEC4;
    std::uint32_t background = 0x1E1F22;
    // Ссылки на палитру сохраняются и в истории: тема меняет уже выведенный текст.
    std::uint16_t foreground_index = 256;
    std::uint16_t background_index = 256;
    std::uint8_t foreground_default = 0;  // 0 — явный цвет, 1 — default fg, 2 — default bg
    std::uint8_t background_default = 0;
    std::uint8_t width = 1;
    std::uint8_t attributes = 0;  // bold=1, underline=2, italic=4, reverse=8, strike=16
};
using Row = std::vector<Cell>;
struct Frame {
    int rows = 0;
    int columns = 0;
    int cursor_row = 0;
    int cursor_column = 0;
    bool cursor_visible = true;
    bool alternate = false;
    std::uint64_t first_line = 0;
    std::uint64_t revision = 0;
    std::string title;
    std::vector<std::shared_ptr<const Row>> lines;
    std::size_t screen_start() const { return lines.size() - static_cast<std::size_t>(rows); }
};
struct Position {
    std::uint64_t line = 0;
    int column = 0;
    friend auto operator<=>(const Position&, const Position&) = default;
};
std::string selected_text(const Frame& frame, Position anchor, Position head);
enum class Key {
    Char,
    Enter,
    Tab,
    Backspace,
    Escape,
    Up,
    Down,
    Left,
    Right,
    Insert,
    Delete,
    Home,
    End,
    PageUp,
    PageDown,
    F1,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,
};
struct Input {
    Key key = Key::Char;
    char32_t character = 0;
    std::uint8_t modifiers = 0;  // Shift=1, Alt=2, Ctrl=4
};
std::string cell_text(const Cell& cell);
std::uint32_t cell_foreground(const Cell& cell, const Palette& palette);
std::uint32_t cell_background(const Cell& cell, const Palette& palette);
class Model {
public:
    static constexpr int kMaxRows = 500;
    static constexpr int kMaxColumns = 1000;
    explicit Model(int rows = 24, int columns = 80, std::size_t scrollback = 2000);
    ~Model();
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;
    Model(Model&&) = delete;
    Model& operator=(Model&&) = delete;
    void feed(std::string_view bytes);
    void resize(int rows, int columns);
    void key(const Input& input);
    void text(std::string_view text);
    void paste(std::string_view text);
    void clear_history();
    void set_palette(const Palette& palette);
    std::string take_output();
    std::shared_ptr<const Frame> frame();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace b3ed::terminal
