// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/contexts.hpp"

#include <algorithm>
#include <cstdint>

namespace b3ed::ui {
namespace {

// Сколько текста вокруг выделения отдаём условиям (защита от гигантских строк).
constexpr std::size_t kMaxContextText = 4096;

}  // namespace

std::optional<bool> EditorContext::evaluate(const ContextCondition& c) const {
    const EditorController* editor = active_();
    const auto known = keys();
    if (std::ranges::find(known, c.key) == known.end()) return std::nullopt;
    if (!editor) return false;  // ключ наш, но редактора нет — условие не выполнено
    const SelectionSet& sels = editor->selections();
    const TextSnapshot& text = editor->document().text();

    // Ключи «по выделению»: match_all — все выделения, иначе — хотя бы одно.
    const auto per_selection = [&](const auto& value_of) {
        const auto test = [&](const Selection& s) { return test_condition(c, value_of(s)); };
        return c.match_all ? std::ranges::all_of(sels, test) : std::ranges::any_of(sels, test);
    };
    if (c.key == "selection_empty") return per_selection([](const Selection& s) { return json::Value(s.empty()); });
    if (c.key == "preceding_text") {
        return per_selection([&](const Selection& s) {
            const std::size_t ls = text.line_start(text.line_of_offset(s.start()));
            const std::size_t from = std::max(ls, s.start() > kMaxContextText ? s.start() - kMaxContextText : 0);
            return json::Value(text.substr(from, s.start() - from));
        });
    }
    if (c.key == "following_text") {
        return per_selection([&](const Selection& s) {
            const std::size_t le = text.line_end(text.line_of_offset(s.end()));
            return json::Value(text.substr(s.end(), std::min(le - s.end(), kMaxContextText)));
        });
    }
    if (c.key == "text") {
        return per_selection([&](const Selection& s) { return json::Value(text.substr(s.start(), std::min(s.length(), kMaxContextText))); });
    }
    if (c.key == "num_selections") return test_condition(c, json::Value(static_cast<std::int64_t>(sels.size())));
    if (c.key == "has_multiple_selections") return test_condition(c, json::Value(sels.size() > 1));
    if (c.key == "word_wrap") return test_condition(c, json::Value(editor->word_wrap_active()));
    if (c.key == "whitespace_visible")
        return test_condition(c, json::Value(editor->options().draw_white_space != WhitespaceMode::None));
    if (c.key == "snippet_active") return test_condition(c, json::Value(editor->snippet_active()));
    if (c.key == "snippet_has_choices") return test_condition(c, json::Value(editor->snippet_choices()));
    return std::nullopt;
}

std::vector<std::string> EditorContext::keys() const {
    return {"selection_empty", "num_selections", "has_multiple_selections", "preceding_text",
            "following_text", "text", "word_wrap", "whitespace_visible", "snippet_active", "snippet_has_choices",};
}

std::optional<bool> SettingsContext::evaluate(const ContextCondition& c) const {
    constexpr std::string_view kPrefix = "setting.";
    if (!c.key.starts_with(kPrefix)) return std::nullopt;
    const std::string_view name = std::string_view(c.key).substr(kPrefix.size());
    if (!settings_->schema().find(name)) return false;  // неизвестная настройка — условие не выполнено
    return test_condition(c, settings_->get(name));
}

std::vector<std::string> SettingsContext::keys() const {
    std::vector<std::string> out;
    for (const auto& spec : settings_->schema().all()) out.push_back("setting." + spec.key);
    return out;
}

bool scope_matches(std::string_view scope, std::string_view selector) {
    while (!selector.empty()) {
        const std::size_t comma = selector.find(',');
        std::string_view alt = selector.substr(0, comma);
        selector = comma == std::string_view::npos ? std::string_view() : selector.substr(comma + 1);
        while (!alt.empty() && alt.front() == ' ') alt.remove_prefix(1);
        while (!alt.empty() && alt.back() == ' ') alt.remove_suffix(1);
        // Совпадение по целым сегментам: "source.c" — не префикс "source.c++".
        if (!alt.empty() && scope.starts_with(alt) && (scope.size() == alt.size() || scope[alt.size()] == '.')) return true;
    }
    return false;
}

std::optional<bool> LanguageContext::evaluate(const ContextCondition& c) const {
    if (c.key != "language" && c.key != "selector") return std::nullopt;
    const std::optional<Info> info = active_();
    if (!info) return false;  // ключ наш, но редактора нет — условие не выполнено
    if (c.key == "language") return test_condition(c, json::Value(info->id));
    const std::string* selector = c.operand.as_string();
    switch (c.op) {
        case ContextCondition::Op::kEqual: return selector && scope_matches(info->scope, *selector);
        case ContextCondition::Op::kNotEqual: return !selector || !scope_matches(info->scope, *selector);
        default: return test_condition(c, json::Value(info->scope));  // regex — по имени области
    }
}

void StateContext::add(std::string key, std::function<json::Value()> value) {
    values_.emplace_back(std::move(key), std::move(value));
}

std::optional<bool> StateContext::evaluate(const ContextCondition& c) const {
    for (const auto& [key, value] : values_)
        if (key == c.key) return test_condition(c, value());
    return std::nullopt;
}

std::vector<std::string> StateContext::keys() const {
    std::vector<std::string> out;
    out.reserve(values_.size());
    for (const auto& kv : values_) out.push_back(kv.first);
    return out;
}

}  // namespace b3ed::ui
