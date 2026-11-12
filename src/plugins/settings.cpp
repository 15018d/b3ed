// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "plugins/settings.hpp"
#include <algorithm>
#include <cmath>
#include "core/utf8.hpp"

namespace b3ed::plugins {
namespace {
bool bounded(const json::Value& value, std::size_t depth, std::size_t& nodes, std::size_t& bytes) {
    if (depth > 16 || ++nodes > 4096) return false;
    if (const auto* text = value.as_string()) {
        bytes += text->size();
        if (!utf8::is_valid(*text)) return false;
    } else if (const auto* array = value.as_array()) {
        for (const auto& item : *array) if (!bounded(item, depth + 1, nodes, bytes)) return false;
    } else if (const auto* object = value.as_object()) {
        for (const auto& [key, item] : *object) {
            bytes += key.size();
            if (!utf8::is_valid(key) || !bounded(item, depth + 1, nodes, bytes)) return false;
        }
    } else if (value.is_number() && !std::isfinite(value.as_number().value_or(0))) {
        return false;
    }
    return bytes <= 32768;
}
bool bounded(const json::Value& value) {
    std::size_t nodes = 0;
    std::size_t bytes = 0;
    return bounded(value, 0, nodes, bytes);
}
bool id_ok(std::string_view id) {
    return !id.empty() && id.size() <= 80 && id.front() >= 'a' && id.front() <= 'z' &&
        std::ranges::all_of(id, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'; });
}
}  // namespace
Result<std::vector<config::SettingSpec>> parse_settings(const json::Value& value) {
    const auto* array = value.as_array();
    if (!array || array->size() > 32) return Error{0, "Plugin can declare at most 32 settings"};
    std::vector<config::SettingSpec> result;
    for (const auto& item : *array) {
        if (!item.as_object()) return Error{0, "Plugin setting must be an object"};
        for (const auto& [key, unused] : *item.as_object())
            if (key != "id" && key != "default" && key != "description" && key != "scope" && key != "min" && key != "max" && key != "choices")
                return Error{0, "Unknown plugin setting field: " + key};
        const auto* id = item.find("id");
        const auto* initial = item.find("default");
        if (!id || !id->as_string() || !id_ok(*id->as_string()) || !initial || initial->is_null() || !bounded(*initial) ||
            std::ranges::find(result, *id->as_string(), &config::SettingSpec::key) != result.end())
            return Error{0, "Plugin setting requires a unique id and a bounded non-null default"};
        config::SettingSpec spec{.key = *id->as_string(), .default_value = *initial, .per_language = true};
        if (const auto* description = item.find("description")) {
            if (!description->as_string() || description->as_string()->size() > 1024) return Error{0, "Invalid plugin setting description"};
            spec.description = *description->as_string();
        }
        if (const auto* scope = item.find("scope")) {
            if (!scope->as_string()) return Error{0, "Invalid plugin setting scope"};
            if (*scope->as_string() == "application") { spec.user_only = true; spec.per_language = false; }
            else if (*scope->as_string() == "window") { spec.per_language = false; }
            else if (*scope->as_string() != "resource") { return Error{0, "Invalid plugin setting scope"}; }
        }
        for (const auto* key : {"min", "max"}) {
            if (const auto* limit = item.find(key)) {
                if (!initial->is_number() || !limit->as_number() || !std::isfinite(*limit->as_number())) return Error{0, "Setting limits require finite numbers"};
                if (std::string_view(key) == "min") spec.min = limit->as_number();
                else spec.max = limit->as_number();
            }
        }
        if (spec.min && spec.max && *spec.min > *spec.max) return Error{0, "Setting min exceeds max"};
        if (const auto* choices = item.find("choices")) {
            if (!initial->is_string() || !choices->as_array() || choices->as_array()->empty() || choices->as_array()->size() > 32)
                return Error{0, "Setting choices require up to 32 strings"};
            for (const auto& choice : *choices->as_array()) {
                if (!choice.as_string() || choice.as_string()->size() > 1024 || std::ranges::find(spec.choices, *choice.as_string()) != spec.choices.end())
                    return Error{0, "Invalid or duplicate setting choice"};
                spec.choices.push_back(*choice.as_string());
            }
        }
        const auto error = config::SettingsSchema::validate(spec, *initial);
        if (!error.empty()) return Error{0, "Invalid plugin setting default: " + error};
        result.push_back(std::move(spec));
    }
    return result;
}
ResolvedSettings resolve_settings(const Manifest& manifest, const config::SettingLayers& layers) {
    ResolvedSettings result;
    for (const auto& spec : manifest.settings) result.values.set(spec.key, spec.default_value);
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const auto* owner = layers[i].find(manifest.id);
        if (!owner) continue;
        const auto diagnose = [&](std::string message) {
            if (result.diagnostics.size() < 32) result.diagnostics.push_back(manifest.id + ": " + std::move(message));
        };
        if (!owner->as_object() || !bounded(*owner)) { diagnose("plugin_settings must be a bounded object"); continue; }
        for (const auto& [key, value] : *owner->as_object()) {
            const auto spec = std::ranges::find(manifest.settings, key, &config::SettingSpec::key);
            if (spec == manifest.settings.end()) { diagnose("Unknown setting: " + key); continue; }
            if ((i >= config::kLayerCount && !spec->per_language) || (i == 1 && spec->user_only)) {
                diagnose("Setting is not allowed in this scope: " + key); continue;
            }
            const auto error = config::SettingsSchema::validate(*spec, value);
            if (!error.empty()) { diagnose(std::string(key).append(": ").append(error)); continue; }
            result.values.set(key, value);
        }
    }
    return result;
}
}  // namespace b3ed::plugins
