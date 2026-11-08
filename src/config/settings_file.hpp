// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Запись одной настройки в пользовательский settings.json с сохранением комментариев,
// порядка и форматирования (как переключатели в меню VS Code пишут в settings.json):
// значение заменяется на месте, новый ключ дописывается перед закрывающей скобкой.
// Файл с синтаксической ошибкой не трогается — возвращается ошибка.

#include <filesystem>
#include <string>
#include <string_view>

#include "core/json.hpp"
#include "core/result.hpp"

namespace b3ed::config {

// Текст файла с изменённым ключом (чистая функция — для тестов и предпросмотра).
Result<std::string> with_setting(std::string_view text, std::string_view key, const json::Value& value);

// Изменить ключ в файле (создать файл и каталог, если их нет); запись атомарная.
Status write_user_setting(const std::filesystem::path& path, std::string_view key, const json::Value& value);

}  // namespace b3ed::config
