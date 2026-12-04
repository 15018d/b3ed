// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "commands/command_registry.hpp"

#include "core/fuzzy.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace b3ed::commands {

Status CommandRegistry::add(CommandInfo info, Handler handler) {
    if (info.name.empty()) return Error{0, "command name is empty"};
    if (find(info.name)) return Error{0, std::format("command \"{}\" is already registered", info.name)};
    if (!handler) return Error{0, std::format("command \"{}\" has no handler", info.name)};
    auto name = info.name;
    entries_.emplace(std::move(name), Entry{std::move(info), std::move(handler)});
    return {};
}

bool CommandRegistry::remove(std::string_view name) {
    const auto entry = entries_.find(name);
    if (entry == entries_.end()) return false;
    entries_.erase(entry);
    return true;
}

std::size_t CommandRegistry::remove_owner(std::string_view owner) {
    if (owner.empty()) return 0;
    // Аргумент может ссылаться на owner внутри удаляемого CommandInfo.
    const std::string owned(owner);
    return std::erase_if(entries_, [&](const auto& entry) { return entry.second.info.owner == owned; });
}

const CommandInfo* CommandRegistry::find(std::string_view name) const noexcept {
    const auto entry = entries_.find(name);
    return entry == entries_.end() ? nullptr : &entry->second.info;
}

std::vector<const CommandInfo*> CommandRegistry::all() const {
    std::vector<const CommandInfo*> out;
    out.reserve(entries_.size());
    for (const auto& [name, entry] : entries_) out.push_back(&entry.info);
    return out;
}

std::string CommandRegistry::suggest(std::string_view unknown) const {
    std::vector<std::string_view> names;
    names.reserve(entries_.size());
    for (const auto& [name, entry] : entries_) names.emplace_back(name);
    return closest_match(unknown, names);
}

Status CommandRegistry::execute(std::string_view name, const json::Object& args) {
    // Команда может выполнять другие команды (макросы, составные команды), но не
    // бесконечно: защита от зацикливания через пользовательские конфиги.
    constexpr int kMaxDepth = 32;
    if (depth_ >= kMaxDepth) return Error{0, std::format("command \"{}\": recursion is too deep", name)};
    // Копия обработчика: команда может перерегистрировать команды (плагины) во время выполнения.
    Handler handler;
    if (const auto entry = entries_.find(name); entry != entries_.end()) handler = entry->second.handler;
    if (!handler) {
        const std::string hint = suggest(name);
        return Error{0, hint.empty() ? std::format("unknown command \"{}\"", name)
                                     : std::format(R"(unknown command "{}" (did you mean "{}"?))", name, hint)};
    }
    const std::string executed_name(name);  // обработчик может удалить собственное описание
    ++depth_;
    Status st = handler(args);
    --depth_;
    if (st) executed_.emit(executed_name, args);
    return st;
}

}  // namespace b3ed::commands
