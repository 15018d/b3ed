// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Последние применённые настройки одного вида. Сравниваем итоговые значения для
// его языка, чтобы чужие изменения не сбрасывали ручные переключатели и отступы.
#include <span>
#include <string>
#include <string_view>

#include "core/json.hpp"
#include "core/piece_tree.hpp"

namespace b3ed::config { class Settings; }
namespace b3ed::ui {
struct EditorOptions;
class EditorSettings {
public:
    static bool affected(std::span<const std::string> keys);
    // Первый вызов и смена языка применяют все параметры. Возвращает true, только
    // если опции изменились; текст и состояние курсоров не затрагиваются.
    bool apply(EditorOptions& options, const TextSnapshot& text, const config::Settings& settings,
               std::string_view language);

private:
    json::Object values_;
    std::string language_;
};
}  // namespace b3ed::ui
