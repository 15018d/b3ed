// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Загрузка и сохранение документов: связывает Document (core) с файловой
// системой (platform). Сохранение атомарное — см. platform/fs.hpp.

#include <filesystem>
#include <functional>

#include "core/document.hpp"
#include "core/result.hpp"

namespace b3ed {

struct LoadedDocument {
    Document document;
    LoadInfo info;
    std::string digest;
    std::string revision;
};

// fallback — стиль переводов строк, если в файле их нет.
Result<LoadedDocument> load_document(const std::filesystem::path& path,
                                     LineEnding fallback = native_line_ending(),
                                     const std::function<bool()>& cancelled = {});

struct SaveOptions {
    // Разрешить замену невыразимых в кодировке байт на U+FFFD (иначе — ошибка).
    bool allow_lossy = false;
};

// Результат публикации отделён от ошибки: fsync каталога может завершиться ошибкой
// после замены файла. Метаданные собираются в работнике, а не позже в UI.
struct SavedDocument {
    bool published = false;
    std::optional<Error> error;
    std::string digest;
    std::optional<std::string> revision;
    std::optional<std::filesystem::file_time_type> mtime;
};
struct SavePolicy {
    bool protect_source = false;  // авто и продолжение уже поставленного явного запроса
    std::optional<std::string> revision;
    std::optional<std::string> digest;
};
SavedDocument save_document_snapshot(const DocumentSnapshot& snapshot,
                                     const std::filesystem::path& path,
                                     const SaveOptions& options = SaveOptions(),
                                     const SavePolicy& policy = SavePolicy(),
                                     const std::function<bool()>& cancelled = {});

// Сохраняет документ в его текущем формате и при успехе помечает его сохранённым.
// Возвращает SHA-256 записанных исходных байтов без повторного чтения файла.
// При ошибке документ не помечается сохранённым. Сбой синхронизации каталога
// возможен уже после публикации файла (см. AtomicFile).
Result<std::string> save_document(Document& doc, const std::filesystem::path& path,
                                  const SaveOptions& options = {});

}  // namespace b3ed
