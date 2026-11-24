// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/panels.hpp"
#include "plugins/validation.hpp"
#include "core/utf8.hpp"
#include <algorithm>
#include <set>

namespace b3ed::plugins {
namespace {
bool line_ok(std::string_view text, std::size_t limit) {
    return text.size() <= limit && utf8::is_valid(text) &&
        std::ranges::none_of(text, [](unsigned char c) { return c < 32 || c == 127; });
}
Result<FormSpec> parse_form(const json::Value& value) {
    FormSpec form;
    const auto* fields = value.find("fields"); const auto* actions = value.find("actions");
    if (!fields || !fields->as_array() || fields->as_array()->empty() || fields->as_array()->size() > 4 ||
        !actions || !actions->as_array() || actions->as_array()->empty() || actions->as_array()->size() > 8)
        return Error{0, "Form requires 1 to 4 fields and 1 to 8 actions"};
    std::set<std::string> ids;
    for (const auto& item : *fields->as_array()) {
        const auto* id = item.find("id"); const auto* label = item.find("label"); const auto* text = item.find("text");
        if (!item.as_object() || item.as_object()->size() != 3 || !id || !id->as_string() || !valid_id(*id->as_string()) ||
            !ids.insert(*id->as_string()).second || !label || !label->as_string() || label->as_string()->empty() ||
            !line_ok(*label->as_string(), 128) || !text || !text->as_string() || !line_ok(*text->as_string(), 8192))
            return Error{0, "Invalid form field (unique id, label and single-line text up to 8192 bytes)"};
        form.fields.push_back({*id->as_string(), *label->as_string(), *text->as_string()});
    }
    ids.clear();
    for (const auto& item : *actions->as_array()) {
        const auto* id = item.find("id"); const auto* label = item.find("label"); const auto* command = item.find("command");
        const auto* disabled = item.find("disabled");
        if (!item.as_object() || item.as_object()->size() != (disabled ? 4U : 3U) || !id || !id->as_string() || !valid_id(*id->as_string()) ||
            !ids.insert(*id->as_string()).second || !label || !label->as_string() || label->as_string()->empty() ||
            !line_ok(*label->as_string(), 128) || !command || !command->as_string() || !valid_id(*command->as_string()) ||
            (disabled && !disabled->as_bool())) return Error{0, "Invalid form action"};
        form.actions.push_back({*id->as_string(), *label->as_string(), *command->as_string(), disabled && disabled->as_bool() == true});
    }
    if (const auto* message = value.find("message")) {
        if (!message->as_string() || !line_ok(*message->as_string(), 1024)) return Error{0, "Invalid form message"};
        form.message = *message->as_string();
    }
    return form;
}
std::size_t panel_bytes(const Panel& panel) {
    std::size_t bytes = panel.text.size();
    if (panel.form) {
        bytes += panel.form->message.size();
        for (const auto& field : panel.form->fields) bytes += field.id.size() + field.label.size() + field.text.size();
        for (const auto& action : panel.form->actions) bytes += action.id.size() + action.label.size() + action.command.size();
    }
    if (panel.document_view) bytes += document_view_bytes(*panel.document_view);
    return bytes;
}
}
Result<PanelOperation> parse_panel(const json::Value& value, bool close, bool interactive, bool document_view) {
    if (!value.as_object()) return Error{0, "Panel options must be an object"};
    PanelOperation result; result.close = close;
    for (const auto& [key, field] : *value.as_object()) {
        if (key == "id" || (!close && (key == "title" || (!interactive && !document_view && key == "text")))) {
            if (!field.as_string()) return Error{0, "Panel text fields must be strings"};
            if (key == "id") result.id = *field.as_string();
            else if (key == "title") result.title = *field.as_string();
            else result.text = *field.as_string();
        } else if (!close && ((!interactive && !document_view && key == "append") || key == "show" || key == "focus")) {
            if (!field.as_bool()) return Error{0, "Panel flags must be boolean"};
            if (key == "append") result.append = *field.as_bool();
            else if (key == "show") result.show = *field.as_bool();
            else result.focus = *field.as_bool();
        } else if ((interactive && (key == "fields" || key == "actions" || key == "message")) ||
                   (document_view && (key == "blocks" || key == "navigation"))) { continue; }
        else { return Error{0, "Unknown panel option: " + key}; }
    }
    if (!valid_id(result.id)) return Error{0, "Invalid panel id"};
    if (close) return result;
    if (result.title.empty() || result.title.size() > 256 || !utf8::is_valid(result.title) ||
        std::ranges::any_of(result.title, [](unsigned char c) { return c < 32 || c == 127; })) return Error{0, "Invalid panel title"};
    if (result.text.size() > 65536 || !utf8::is_valid(result.text) ||
        std::ranges::any_of(result.text, [](unsigned char c) { return (c < 32 && c != '\n' && c != '\t') || c == 127; })) return Error{0, "Invalid panel text (maximum 64 KiB, LF and tabs allowed)"};
    if (result.focus && !result.show) return Error{0, "Panel focus requires show=true"};
    if (interactive) { auto form = parse_form(value); if (!form) return form.error(); result.form = std::move(*form); }
    if (document_view) { auto view = parse_document_view(value); if (!view) return view.error(); result.document_view = std::move(*view); }
    return result;
}
Result<json::Object> form_arguments(const FormSpec& form, const std::vector<std::string>& values) {
    if (values.size() != form.fields.size()) return Error{0, "Invalid form field count"};
    json::Object args;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (!line_ok(values[i], 8192)) return Error{0, "Form fields require single-line UTF-8 up to 8192 bytes"};
        args.set(form.fields[i].id, values[i]);
    }
    return args;
}
Status PanelStore::apply(std::string_view owner, std::span<const PanelOperation> operations) {
    if (!valid_id(owner) || operations.size() > 64) return Error{0, "Invalid panel owner or batch"};
    auto next = panels_;
    for (const auto& op : operations) {
        const Key key{std::string(owner), op.id};
        if (op.close) { next.erase(key); continue; }
        auto& panel = next[key]; panel.owner = owner; panel.id = op.id; panel.title = op.title;
        panel.form = op.form; panel.document_view = op.document_view; ++panel.revision;
        if (op.append) panel.text += op.text;
        else panel.text = op.text;
        if (panel_bytes(panel) > std::size_t{256} * 1024) return Error{0, "Panel text exceeds 256 KiB"};
        std::size_t owned = 0;
        std::size_t bytes = 0;
        for (const auto& [unused, entry] : next) { owned += entry.owner == owner ? 1U : 0U; bytes += panel_bytes(entry); }
        if (owned > 8 || next.size() > 64 || bytes > std::size_t{2} * 1024 * 1024) return Error{0, "Plugin panel quota exceeded"};
    }
    panels_ = std::move(next); return {};
}
void PanelStore::remove_owner(std::string_view owner) {
    std::erase_if(panels_, [&](const auto& entry) { return entry.second.owner == owner; });
}
const Panel* PanelStore::find(const Key& key) const {
    const auto found = panels_.find(key); return found == panels_.end() ? nullptr : &found->second;
}
}  // namespace b3ed::plugins
