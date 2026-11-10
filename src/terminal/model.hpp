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
struct Cell {
    std::array<char32_t, 6> chars{};
    std::uint32_t foreground = 0xBCBEC4;
    std::uint32_t background = 0x1E1F22;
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
    std::string take_output();
    std::shared_ptr<const Frame> frame();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace b3ed::terminal
