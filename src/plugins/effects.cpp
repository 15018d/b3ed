// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/effects.hpp"
#include <algorithm>
#include "core/utf8.hpp"

namespace b3ed::plugins {
Result<Effects> plan_effects(const json::Value& result, std::string_view text) {
    const auto* success = result.find("ok");
    if (!success || success->as_bool() != true) {
        const auto* error = result.find("error");
        return Error{0, error && error->as_string() ? *error->as_string() : "Plugin execution failed"};
    }
    const auto* value = result.find("effects");
    const auto* array = value ? value->as_array() : nullptr;
    if (!array || array->size() > 64) return Error{0, "Invalid plugin effects"};
    Effects plan;
    std::size_t bytes = 0;
    for (const auto& effect : *array) {
        const auto* type = effect.find("type");
        if (!type || !type->as_string()) return Error{0, "Invalid plugin effect type"};
        if (*type->as_string() == "edit") {
            const auto* entries = effect.find("edits");
            if (!entries || !entries->as_array()) return Error{0, "Invalid plugin edit list"};
            for (const auto& entry : *entries->as_array()) {
                const auto* begin = entry.find("start");
                const auto* finish = entry.find("finish");
                const auto* replacement = entry.find("text");
                const auto start = begin ? begin->as_integer() : std::nullopt;
                const auto end = finish ? finish->as_integer() : std::nullopt;
                if (!start || !end || *start < 0 || *end < *start || static_cast<std::uint64_t>(*end) > text.size() ||
                    !replacement || !replacement->as_string() || !utf8::is_valid(*replacement->as_string()))
                    return Error{0, "Invalid plugin edit range or replacement text"};
                const auto boundary = [&](std::size_t at) { return at == text.size() || !utf8::is_continuation(static_cast<unsigned char>(text[at])); };
                if (!boundary(static_cast<std::size_t>(*start)) || !boundary(static_cast<std::size_t>(*end)))
                    return Error{0, "Plugin edit splits a UTF-8 character"};
                bytes += replacement->as_string()->size();
                if (plan.edits.size() >= 128 || bytes > (std::size_t{1} << 20U)) return Error{0, "Plugin edits exceed their size limit"};
                plan.edits.push_back({{static_cast<std::size_t>(*start), static_cast<std::size_t>(*end)}, *replacement->as_string()});
            }
        } else if (*type->as_string() == "command") {
            const auto* name = effect.find("name");
            const auto* args = effect.find("args");
            if (!name || !name->as_string() || name->as_string()->empty() || name->as_string()->size() > 256 ||
                !args || !args->as_object()) return Error{0, "Invalid editor command requested by plugin"};
            plan.commands.push_back({*name->as_string(), *args->as_object()});
        } else if (*type->as_string() == "panel" || *type->as_string() == "close_panel" || *type->as_string() == "form" || *type->as_string() == "document_view") {
            const auto* options = effect.find("options");
            if (!options) return Error{0, "Missing panel options"};
            auto panel = parse_panel(*options, *type->as_string() == "close_panel", *type->as_string() == "form", *type->as_string() == "document_view");
            if (!panel) return panel.error();
            if (panel->document_view) { const auto status = validate_document_view(*panel->document_view, text); if (!status) return status.error(); }
            plan.panels.push_back(std::move(*panel));
        } else if (*type->as_string() == "decorations" || *type->as_string() == "clear_decorations") {
            const auto* options = effect.find("options");
            if (!options) return Error{0, "Missing decoration options"};
            auto decorations = parse_decorations(*options, *type->as_string() == "clear_decorations");
            if (!decorations) return decorations.error();
            plan.decorations.push_back(std::move(*decorations));
        } else if (*type->as_string() == "start_task" || *type->as_string() == "cancel_task") {
            auto task = parse_task(effect, *type->as_string() == "cancel_task");
            if (!task) return task.error();
            plan.tasks.push_back(std::move(*task));
        } else if (*type->as_string() == "completions") {
            const auto* options = effect.find("options");
            if (!options || plan.completions) return Error{0, "Invalid completion request"};
            auto parsed = parse_completions(*options, text); if (!parsed) return parsed.error();
            plan.completions = std::move(*parsed);
        } else if (*type->as_string() == "quick_pick") {
            const auto* token = effect.find("token");
            const auto* options = effect.find("options");
            if (plan.quick_pick || !token || !token->is_integer() || token->as_integer().value_or(0) <= 0 || !options)
                return Error{0, "Invalid quick_pick request"};
            auto pick = parse_quick_pick(*options);
            if (!pick) return pick.error();
            plan.quick_pick = QuickPickRequest{token->as_integer().value_or(0), std::move(*pick)};
        } else if (*type->as_string() == "status" || *type->as_string() == "log") {
            const auto* message = effect.find("text");
            if (!message || !message->as_string() || message->as_string()->size() > 32768 || !utf8::is_valid(*message->as_string()))
                return Error{0, "Invalid plugin message"};
            if (*type->as_string() == "log") plan.logs.push_back(*message->as_string());
            else plan.status = *message->as_string();
        } else { return Error{0, "Unknown plugin effect"}; }
    }
    const int ui_kinds = (plan.quick_pick ? 1 : 0) + (plan.completions ? 1 : 0) + (plan.panels.empty() ? 0 : 1) +
        (plan.decorations.empty() ? 0 : 1) + (std::ranges::any_of(plan.tasks, [](const auto& task) { return task.token > 0; }) ? 1 : 0);
    if (ui_kinds > 1 || (ui_kinds != 0 && (!plan.edits.empty() || !plan.commands.empty())))
        return Error{0, "UI requests cannot be combined with edits, commands or another UI kind"};
    std::ranges::stable_sort(plan.edits, {}, [](const auto& edit) { return edit.range.start; });
    std::size_t end = 0;
    for (const auto& edit : plan.edits) {
        if (edit.range.start < end) return Error{0, "Plugin edits overlap"};
        end = edit.range.end;
    }
    return plan;
}
}  // namespace b3ed::plugins
