// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Кеймап: сочетание клавиш → имя команды ("editor.undo", "app.save", ...).
//
// Команды адресуются по имени, а не по enum: так одна таблица связывает и команды
// редактора, и команды приложения, а позже — пользовательские настройки и плагины.
// TODO(фаза 5): аккорды (Ctrl+K Ctrl+C), контексты (when), загрузка из конфига.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "platform/window/window.hpp"

namespace b3ed::ui {

struct KeyChord {
    platform::Key key = platform::Key::Unknown;
    char32_t ch = 0;  // для Key::Char — символ клавиши (строчный латинский)
    platform::Modifiers mods = platform::kModNone;

    friend bool operator==(const KeyChord&, const KeyChord&) = default;
};

// "ctrl+shift+z", "alt+up", "f3", "ctrl+/" → KeyChord. Регистр не важен.
std::optional<KeyChord> parse_chord(std::string_view text);
std::string format_chord(const KeyChord& chord);

class Keymap {
public:
    // Привязать (последняя привязка того же сочетания побеждает).
    void bind(const KeyChord& chord, std::string command);
    // Удобная форма: bind("ctrl+z", "editor.undo"). Невалидное сочетание — false.
    bool bind(std::string_view chord, std::string command);

    // Команда для нажатия (KeyEvent::down) или nullopt.
    std::optional<std::string_view> lookup(const platform::KeyEvent& ev) const;

    std::size_t size() const noexcept { return bindings_.size(); }

private:
    struct Binding {
        KeyChord chord;
        std::string command;
    };
    std::vector<Binding> bindings_;
};

// Привязки по умолчанию (в духе Sublime Text / VS Code для Linux и Windows).
Keymap default_keymap();

}  // namespace b3ed::ui
