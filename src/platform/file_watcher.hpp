// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Слежение за каталогами: создание, удаление, переименование и запись файлов.
// Linux — inotify, FreeBSD — kqueue (свой поток, без периодического опроса).
// Если наблюдатель недоступен, available() == false: приложение проверяет файлы
// при возврате фокуса в окно.
//
// Каталоги — не рекурсивно: приложение подписывается только на то, что показывает
// (раскрытые папки дерева, каталоги открытых файлов). kqueue требует fd также для
// обычных файлов в этих каталогах; watch может отказать при достижении RLIMIT_NOFILE.

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace b3ed::platform {

struct FileChange {
    enum class Kind : std::uint8_t {
        kCreated,   // появился (в т. ч. переименованием сюда)
        kDeleted,   // исчез (в т. ч. переименованием отсюда)
        kModified,  // записан (закрыт после записи)
        kOverflow,  // очередь переполнена — перечитать всё
    };
    Kind kind = Kind::kModified;
    std::filesystem::path dir;
    std::string name;  // имя в dir (UTF-8); пусто для kOverflow
};

class FileWatcher {
public:
    // notify вызывается из потока наблюдателя, когда появились изменения (не чаще, чем
    // их забирают) — обычно Platform::wake(). Должен быть потокобезопасным.
    explicit FileWatcher(std::function<void()> notify);
    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;
    FileWatcher(FileWatcher&&) = delete;
    FileWatcher& operator=(FileWatcher&&) = delete;
    ~FileWatcher();

    bool available() const noexcept;
    // Следить за каталогом (повторно — ничего). false — не удалось (нет каталога, лимит).
    bool watch(const std::filesystem::path& dir);
    void unwatch(const std::filesystem::path& dir);
    std::vector<std::filesystem::path> watched() const;
    // Накопленные изменения (из UI-потока).
    std::vector<FileChange> take_changes();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace b3ed::platform
