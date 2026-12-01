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
//
// Контекст — условия, при которых привязка активна (все должны выполниться):
//   "context": [ { "key": "selection_empty", "operator": "equal", "operand": false, "match_all": true } ]
// Значения ключей дают провайдеры (ContextProvider): редактор, настройки, позже — панели,
// язык файла, плагины. Привязки с одной последовательностью клавиш, но разными
// контекстами сосуществуют; побеждает последняя подходящая.
// Объект принадлежит UI-потоку. Индексы меняются вместе с привязками, контексты — живые.

#include <compare>
#include <cstdint>
#include <map>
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

    friend auto operator<=>(const KeyChord&, const KeyChord&) = default;
};

// "ctrl+shift+z", "alt+up", "f3", "ctrl+/" → KeyChord. Регистр не важен.
std::optional<KeyChord> parse_chord(std::string_view text);
std::string format_chord(const KeyChord& chord);
std::string format_keys(const std::vector<KeyChord>& keys);  // "ctrl+k ctrl+u"

struct ContextCondition {
    enum class Op : std::uint8_t { kEqual, kNotEqual, kRegexMatch, kNotRegexMatch, kRegexContains, kNotRegexContains };

    std::string key;
    Op op = Op::kEqual;
    json::Value operand = true;  // как в Sublime: по умолчанию «равно true»
    bool match_all = false;      // для ключей «по выделению»: все выделения или хотя бы одно

    friend bool operator==(const ContextCondition&, const ContextCondition&) = default;
};

std::optional<ContextCondition::Op> parse_context_operator(std::string_view name) noexcept;

// Проверить одно значение по условию (equal — с числовым сравнением 1 == 1.0;
// regex_match — по всей строке, regex_contains — по вхождению).
bool test_condition(const ContextCondition& c, const json::Value& actual);

// Источник значений контекста.
class ContextProvider {
public:
    ContextProvider() = default;
    ContextProvider(const ContextProvider&) = delete;
    ContextProvider& operator=(const ContextProvider&) = delete;
    ContextProvider(ContextProvider&&) = delete;
    ContextProvider& operator=(ContextProvider&&) = delete;
    virtual ~ContextProvider() = default;

    // Выполнено ли условие; nullopt — ключ этому провайдеру неизвестен.
    virtual std::optional<bool> evaluate(const ContextCondition& c) const = 0;
    // Известные провайдеру ключи (для проверки keybindings.json и подсказок).
    virtual std::vector<std::string> keys() const = 0;
};

// Цепочка провайдеров: первый, знающий ключ, отвечает.
class ContextChain final : public ContextProvider {
public:
    void add(const ContextProvider& p) { providers_.push_back(&p); }
    std::optional<bool> evaluate(const ContextCondition& c) const override;
    std::vector<std::string> keys() const override;

private:
    std::vector<const ContextProvider*> providers_;
};

// NOLINTBEGIN(readability-redundant-member-init): явные «= {}» нужны GCC для designated/aggregate init
struct Binding {
    std::vector<KeyChord> keys = {};
    std::string command = {};
    json::Object args = {};
    std::vector<ContextCondition> context = {};  // пусто — привязка активна всегда
};
// NOLINTEND(readability-redundant-member-init)

class Keymap {
public:
    // Добавить привязку; та же последовательность клавиш с тем же контекстом заменяет
    // прежнюю. Пустая команда без контекста отключает все варианты этих клавиш;
    // с контекстом — только вариант с теми же условиями.
    void bind(Binding binding);
    // Удобная форма для одного сочетания: bind("ctrl+z", "editor.undo").
    bool bind(std::string_view chord, std::string command, json::Object args = {});

    // Загрузить привязки из JSON поверх текущих. Синтаксическая ошибка — Error (кеймап
    // не меняется). Проблемы отдельных записей (неизвестная команда, неверное сочетание)
    // добавляются в diagnostics, остальные записи применяются. registry / contexts — для
    // проверки имён команд и ключей контекста (nullptr — без проверки).
    Status load_json(std::string_view text, std::string_view source, const commands::CommandRegistry* registry,
                     std::vector<std::string>& diagnostics, const ContextProvider* contexts = nullptr);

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
    // Подать нажатие (KeyEvent::down). Помнит начатую последовательность. contexts —
    // текущие значения контекста (nullptr — привязки с контекстом не активны).
    Match feed(const platform::KeyEvent& ev, const ContextProvider* contexts = nullptr);
    void reset_pending() noexcept { pending_.clear(); }
    const std::vector<KeyChord>& pending() const noexcept { return pending_; }

    // Сочетание для команды с этими аргументами (последняя действующая безусловная привязка) —
    // для палитры и меню.
    // contexts — учитывать и условные привязки, чьи условия выполнены сейчас.
    std::optional<std::string> shortcut_for(std::string_view command, const json::Object& args = {},
                                            const ContextProvider* contexts = nullptr) const;
    const std::vector<Binding>& bindings() const noexcept { return bindings_; }
    std::size_t size() const noexcept { return bindings_.size(); }

private:
    void ensure_index() const;
    std::vector<Binding> bindings_;
    std::vector<KeyChord> pending_;
    // Только индексы привязок: результаты проверки контекстов никогда не кешируются.
    mutable std::map<KeyChord, std::vector<std::size_t>> by_first_;
    mutable std::map<std::string, std::vector<std::size_t>, std::less<>> by_command_;
    mutable bool index_dirty_ = true;
};

// Кеймап по умолчанию: встроенный default_keybindings.json. Ошибки в нём — ошибка сборки
// (проверяется тестом), поэтому diagnostics здесь только для отладки.
Keymap default_keymap(const commands::CommandRegistry* registry = nullptr,
                      std::vector<std::string>* diagnostics = nullptr, const ContextProvider* contexts = nullptr);

// Текст встроенного кеймапа (для «скопировать в пользовательский файл»).
std::string_view default_keybindings_text() noexcept;

// Разобрать массив условий "context" (формат Sublime). check_keys — сверять ключи с
// known_keys (с подсказкой при опечатке). false — запись отвергнута (причина — в diagnostics).
bool parse_context(const json::Value& value, const std::string& where, const std::vector<std::string>& known_keys,
                   bool check_keys, std::vector<ContextCondition>& out, std::vector<std::string>& diagnostics);
// Все условия выполнены (пустой список — всегда; неизвестный ключ — нет).
bool conditions_hold(const std::vector<ContextCondition>& conditions, const ContextProvider* contexts);

// Сочетание для людей (меню, палитра, подсказки): "ctrl+shift+p" → "Ctrl+Shift+P",
// "ctrl+k ctrl+u" → "Ctrl+K Ctrl+U", "ctrl+pagedown" → "Ctrl+PgDn".
std::string display_keys(std::string_view keys);

}  // namespace b3ed::ui
