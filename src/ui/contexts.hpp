// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Провайдеры контекста для привязок клавиш.
//
// EditorContext — состояние редактора (ключи «по выделению» учитывают match_all):
//   selection_empty         bool    выделение пустое (каретка)
//   num_selections          int     число выделений
//   has_multiple_selections bool    больше одного выделения
//   preceding_text          string  текст строки до начала выделения
//   following_text          string  текст строки после конца выделения
//   text                    string  выделенный текст
//   word_wrap               bool    включён мягкий перенос
//   whitespace_visible      bool    включён показ пробелов и табуляции
//   snippet_active          bool    курсоры в текущем заполнителе сниппета
//   snippet_has_choices     bool    у заполнителя есть варианты выбора
// SettingsContext — "setting.<имя>": значение настройки.
// LanguageContext — язык файла в активном редакторе:
//   language  string  id языка ("cpp", "python"; "plain" — без языка), как в "[cpp]" и file_associations
//   selector  —       селектор областей, как в Sublime: "source.python", "source.c, source.c++"
//                     (альтернативы через запятую; "source.shell" подходит и к "source.shell.bash")

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "config/settings.hpp"
#include "ui/editor_controller.hpp"
#include "ui/keymap.hpp"

namespace b3ed::ui {

class EditorContext final : public ContextProvider {
public:
    // Активный редактор (в фокусе: основной или поле ввода палитры); nullptr — нет редактора.
    explicit EditorContext(std::function<const EditorController*()> active) : active_(std::move(active)) {}
    explicit EditorContext(const EditorController& editor) : active_([&editor] { return &editor; }) {}
    std::optional<bool> evaluate(const ContextCondition& c) const override;
    std::vector<std::string> keys() const override;

private:
    std::function<const EditorController*()> active_;
};

class SettingsContext final : public ContextProvider {
public:
    explicit SettingsContext(const config::Settings& settings) noexcept : settings_(&settings) {}
    std::optional<bool> evaluate(const ContextCondition& c) const override;
    std::vector<std::string> keys() const override;

private:
    const config::Settings* settings_;
};

class LanguageContext final : public ContextProvider {
public:
    struct Info {
        std::string id = "plain";
        std::string scope = "text.plain";
    };
    // Язык активного редактора; nullopt — редактора нет.
    explicit LanguageContext(std::function<std::optional<Info>()> active) : active_(std::move(active)) {}
    std::optional<bool> evaluate(const ContextCondition& c) const override;
    std::vector<std::string> keys() const override { return {"language", "selector"}; }

private:
    std::function<std::optional<Info>()> active_;
};

// Подходит ли область scope ("source.shell.bash") к селектору ("source.c, source.shell").
bool scope_matches(std::string_view scope, std::string_view selector);

// Ключи-состояния приложения: ключ → функция, дающая текущее значение (overlay_visible,
// sidebar_has_focus, ...). Расширяется без новых классов — в том числе плагинами.
class StateContext final : public ContextProvider {
public:
    void add(std::string key, std::function<json::Value()> value);
    std::optional<bool> evaluate(const ContextCondition& c) const override;
    std::vector<std::string> keys() const override;

private:
    std::vector<std::pair<std::string, std::function<json::Value()>>> values_;
};

}  // namespace b3ed::ui
