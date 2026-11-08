// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Файловые операции, которым нужна платформенная специфика.
//
// Сохранение всегда атомарное: данные пишутся во временный файл рядом с целевым,
// сбрасываются на диск и только потом подменяют оригинал. При сбое на любом шаге
// (нет места, обрыв питания, ошибка кодирования) исходный файл остаётся нетронутым.
//
// Поведение при перезаписи существующего файла:
//  * символьные ссылки сохраняются — пишется файл, на который они указывают;
//  * права доступа (и владелец, если позволено) копируются с оригинала;
//    на Windows ReplaceFileW переносит атрибуты и ACL;
//  * файл, доступный только для чтения, не перезаписывается (ошибка);
//  * известное ограничение: жёсткие ссылки «отцепляются» (как у большинства
//    редакторов с атомарным сохранением); расширенные атрибуты POSIX не копируются.

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "core/result.hpp"

namespace b3ed::fs {

// Путь в UTF-8 (для сообщений и логов).
std::string to_utf8(const std::filesystem::path& p);
// Путь из UTF-8 (имена от платформы: перетаскивание файлов, диалоги).
std::filesystem::path from_utf8(std::string_view utf8);

// Читает файл целиком. Каталог или отсутствующий файл — ошибка.
Result<std::string> read_file(const std::filesystem::path& path);

// Временный файл, который при commit() атомарно подменяет целевой.
// Если commit() не вызван (или не удался), деструктор удаляет временный файл.
class AtomicFile {
public:
    static Result<AtomicFile> create(const std::filesystem::path& target);

    AtomicFile(AtomicFile&& other) noexcept;
    AtomicFile& operator=(AtomicFile&& other) noexcept;
    AtomicFile(const AtomicFile&) = delete;
    AtomicFile& operator=(const AtomicFile&) = delete;
    ~AtomicFile();

    Status write(std::string_view data);
    Status commit();

    // Куда в итоге будут записаны данные (после разрешения символьных ссылок).
    const std::filesystem::path& target() const noexcept { return target_; }

private:
    AtomicFile() = default;
    void abort() noexcept;

    std::filesystem::path target_;
    std::filesystem::path temp_;
#ifdef _WIN32
    void* handle_ = nullptr;  // HANDLE
#else
    int fd_ = -1;
#endif
};

// Каталог пользовательской конфигурации b3ed (не создаётся):
// Linux — $XDG_CONFIG_HOME/b3ed или ~/.config/b3ed; Windows — %APPDATA%\b3ed.
// nullopt, если ни одна из переменных окружения не задана.
std::optional<std::filesystem::path> config_dir();
// Домашний каталог пользователя ("~" в путях).
std::optional<std::filesystem::path> home_dir();

// Время последнего изменения файла (для перезагрузки конфигов при изменении).
std::optional<std::filesystem::file_time_type> modification_time(const std::filesystem::path& path);

// Удобная обёртка: записать data в path атомарно.
Status write_file_atomic(const std::filesystem::path& path, std::string_view data);

}  // namespace b3ed::fs
