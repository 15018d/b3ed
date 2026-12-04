// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Реестр команд: всё, что делает редактор, — именованная команда с аргументами.
//
// Единая точка входа для клавиш (keybindings.json), --exec, палитры команд и
// плагинов (позже — макросов). Аргументы — JSON-объект (как "args" в кеймапе Sublime).
// Сигнал on_executed() — основа записи макросов и журнала команд.

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/json.hpp"
#include "core/result.hpp"
#include "core/signal.hpp"

namespace b3ed::commands {

// Имена расширений могут появиться после фонового чтения манифестов.
inline bool dynamic_command(std::string_view name) { return name.starts_with("plugin.") && name.size() > 7; }

// NOLINTBEGIN(readability-redundant-member-init): явные «= {}» нужны GCC для designated init
struct CommandInfo {
    std::string name = {};   // "editor.cursor_left" — стабильный идентификатор
    std::string title = {};  // "Cursor Left" — для палитры команд
    bool requires_args = false;  // без аргументов не выполнить — в палитре не показывается
    std::string owner = {};  // непустой id владельца для групповой очистки
};
// NOLINTEND(readability-redundant-member-init)

using Handler = std::function<Status(const json::Object& args)>;

class CommandRegistry {
public:
    // Регистрация; повторное имя — ошибка (одна команда — один владелец).
    Status add(CommandInfo info, Handler handler);
    bool remove(std::string_view name);
    // Удалить команды ровно одного владельца. Пустой id не снимает постоянные команды.
    // Возвращает число удалённых команд; текущий вызов обработчика завершится нормально.
    std::size_t remove_owner(std::string_view owner);

    const CommandInfo* find(std::string_view name) const noexcept;
    std::vector<const CommandInfo*> all() const;  // по имени, для палитры
    // Ближайшее известное имя (подсказка при опечатке в keybindings.json) или пусто.
    std::string suggest(std::string_view unknown) const;

    // Выполнить. Неизвестная команда или ошибка обработчика — Error.
    Status execute(std::string_view name, const json::Object& args = {});

    // После успешного выполнения: (имя, аргументы).
    Signal<std::string_view, const json::Object&>& on_executed() noexcept { return executed_; }

private:
    struct Entry {
        CommandInfo info;
        Handler handler;
    };
    std::map<std::string, Entry, std::less<>> entries_;
    Signal<std::string_view, const json::Object&> executed_;
    int depth_ = 0;  // вложенность выполнения (команда, вызывающая команду)
};

}  // namespace b3ed::commands
