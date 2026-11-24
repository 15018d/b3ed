// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Ограниченная модель текстовых панелей: владение по плагину, без виджетов и Lua-ссылок.
#include "core/json.hpp"
#include "plugins/document_view.hpp"
#include <map>
#include <span>

namespace b3ed::plugins {
struct FormField { std::string id; std::string label; std::string text; };
struct FormAction { std::string id; std::string label; std::string command; bool disabled = false; };
struct FormSpec {
    std::vector<FormField> fields;
    std::vector<FormAction> actions;
    std::string message;
};
struct PanelOperation {
    std::string id;
    std::string title;
    std::string text;
    bool append = false;
    bool show = true;
    bool focus = false;
    bool close = false;
    std::optional<FormSpec> form;
    std::optional<DocumentViewSpec> document_view;
};
Result<PanelOperation> parse_panel(const json::Value& value, bool close = false, bool interactive = false, bool document_view = false);
Result<json::Object> form_arguments(const FormSpec& form, const std::vector<std::string>& values);
struct Panel {
    std::string owner;
    std::string id;
    std::string title;
    std::string text;
    std::optional<FormSpec> form;
    std::optional<DocumentViewSpec> document_view;
    std::uint64_t revision = 0;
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
