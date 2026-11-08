// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Кеймап: последовательность сочетаний клавиш → команда с аргументами.
//
// Формат — как в Sublime Text (keybindings.json):
//   [
//     { "keys": ["ctrl+d"], "command": "editor.add_next_occurrence" },
//     { "keys": ["ctrl+k", "ctrl+u"], "command": "editor.insert", "args": {"text": "TODO"} },
//     { "keys": ["ctrl+q"], "command": "" }                 // отключить привязку
//   ]
// Кеймап по умолчанию — такой же JSON (ui/default_keybindings.json), встроенный в
// бинарник; пользовательский файл грузится поверх: то же сочетание заменяет привязку.
//
// Привязки описывают КЛАВИШИ, а не символы: "ctrl+shift+=", а не "ctrl++".
// TODO: контексты ("context": [...] — активно только при условии).

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "commands/command_registry.hpp"
#include "core/json.hpp"
#include "core/result.hpp"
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
std::string format_keys(const std::vector<KeyChord>& keys);  // "ctrl+k ctrl+u"

struct Binding {
    std::vector<KeyChord> keys;
    std::string command;
    json::Object args;
};

class Keymap {
public:
    // Добавить привязку; та же последовательность клавиш заменяет прежнюю.
    // Пустая команда — отключить привязку этой последовательности.
    void bind(Binding binding);
    // Удобная форма для одного сочетания: bind("ctrl+z", "editor.undo").
    bool bind(std::string_view chord, std::string command, json::Object args = {});

    // Загрузить привязки из JSON поверх текущих. Синтаксическая ошибка — Error (кеймап
    // не меняется). Проблемы отдельных записей (неизвестная команда, неверное сочетание)
    // добавляются в diagnostics, остальные записи применяются. registry — для проверки
    // имён команд (nullptr — без проверки).
    Status load_json(std::string_view text, std::string_view source, const commands::CommandRegistry* registry,
                     std::vector<std::string>& diagnostics);

    // Результат нажатия.
    struct Match {
        enum class Kind {
            kNone,     // не привязано
            kPrefix,   // начало последовательности — ждём следующее сочетание
            kCommand,  // полная последовательность — выполнить binding
        };
        Kind kind = Kind::kNone;
        const Binding* binding = nullptr;
        bool cancelled_sequence = false;  // kNone после префикса: «ctrl+k x» — не команда
    };
    // Подать нажатие (KeyEvent::down). Помнит начатую последовательность.
    Match feed(const platform::KeyEvent& ev);
    void reset_pending() noexcept { pending_.clear(); }
    const std::vector<KeyChord>& pending() const noexcept { return pending_; }

    // Сочетание для команды (последняя привязка) — для палитры и меню.
    std::optional<std::string> shortcut_for(std::string_view command) const;
    const std::vector<Binding>& bindings() const noexcept { return bindings_; }
    std::size_t size() const noexcept { return bindings_.size(); }

private:
    std::vector<Binding> bindings_;
    std::vector<KeyChord> pending_;
};

// Кеймап по умолчанию: встроенный default_keybindings.json. Ошибки в нём — ошибка сборки
// (проверяется тестом), поэтому diagnostics здесь только для отладки.
Keymap default_keymap(const commands::CommandRegistry* registry = nullptr,
                      std::vector<std::string>* diagnostics = nullptr);

// Текст встроенного кеймапа (для «скопировать в пользовательский файл»).
std::string_view default_keybindings_text() noexcept;

}  // namespace b3ed::ui
