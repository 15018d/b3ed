// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Ограниченная модель текстовых панелей: владение по плагину, без виджетов и Lua-ссылок.
#include "core/json.hpp"
#include <map>
#include <span>

namespace b3ed::plugins {
struct PanelOperation {
    std::string id;
    std::string title;
    std::string text;
    bool append = false;
    bool show = true;
    bool focus = false;
    bool close = false;
};
Result<PanelOperation> parse_panel(const json::Value& value, bool close = false);
struct Panel {
    std::string owner;
    std::string id;
    std::string title;
    std::string text;
};
class PanelStore {
public:
    using Key = std::pair<std::string, std::string>;
    // Весь пакет применяется атомарно; переполнение не портит старый вывод.
    Status apply(std::string_view owner, std::span<const PanelOperation> operations);
    void remove_owner(std::string_view owner);
    void clear() { panels_.clear(); }
    const Panel* find(const Key& key) const;
    const std::map<Key, Panel>& all() const noexcept { return panels_; }
private:
    std::map<Key, Panel> panels_;
};
}  // namespace b3ed::plugins
