// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Файловые операции, которым нужна платформенная специфика.
//
// Сохранение атомарное: данные пишутся во временный файл рядом с целевым,
// сбрасываются на диск и только потом подменяют оригинал. Ошибка до публикации
// сохраняет оригинал; ошибка fsync каталога возможна уже после замены.
//
// Поведение при перезаписи существующего файла:
//  * символьные ссылки сохраняются — пишется файл, на который они указывают;
//  * права доступа (и владелец, если позволено) копируются с оригинала;
//  * сохраняются только обычные файлы с правом записи (иначе — ошибка);
//  * известное ограничение: жёсткие ссылки «отцепляются» (как у большинства
//    редакторов с атомарным сохранением); расширенные атрибуты POSIX не копируются.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "core/result.hpp"

namespace b3ed::fs {

// Абсолютный путь текущего исполняемого файла (для запуска изолированного хоста).
Result<std::filesystem::path> executable_path();

// Путь в UTF-8 (для сообщений и логов).
std::string to_utf8(const std::filesystem::path& p);
// UTF-8 с разделителем / (URI, git, относительные имена).
std::string to_generic_utf8(const std::filesystem::path& p);
// Путь из UTF-8 (имена от платформы: перетаскивание файлов, диалоги).
std::filesystem::path from_utf8(std::string_view utf8);
// Проверить ограничения путей платформы до normal/canonical в std::filesystem.
Status check_path_support(const std::filesystem::path& path);
// Канонический путь существующего объекта: разрешает ссылки и восстанавливает
// фактический регистр имени на Windows, в том числе для ключей сессий.
Result<std::filesystem::path> canonical_path(const std::filesystem::path& path);

// Читает обычный файл целиком. FIFO, устройства и каталоги — ошибка.
Result<std::string> read_file(const std::filesystem::path& path);
// Ограниченное чтение обычного файла через проверенный открытый дескриптор.
// Содержимое не декодируется; рост файла также ограничен. Ссылки разрешаются ОС.
inline constexpr int kErrorTooLarge = -5;
inline constexpr int kErrorNotRegular = -6;
// Отмена проверяется до открытия и между блоками; текущий системный вызов не прерывается.
Result<std::string> read_file_bounded(const std::filesystem::path& path, std::size_t limit,
                                      const std::function<bool()>& cancelled = {});

struct FileSnapshot {
    std::string bytes;
    std::string revision;
    std::string digest;
};
// Согласованное чтение документа: объём ограничен размером открытого файла,
// метаданные fd и путь проверяются после чтения. Рост/усечение/подмена — конфликт.
// SHA-256 вычисляется по тем же блокам, без второго прохода по исходным байтам.
// Виртуальные файлы с недостоверным st_size читаются через read_file_bounded.
Result<FileSnapshot> read_file_snapshot(const std::filesystem::path& path,
                                         const std::function<bool()>& cancelled = {});

// Временный файл, который при commit() атомарно подменяет целевой.
// Если commit() не вызван (или не удался), деструктор удаляет временный файл.
class AtomicFile {
public:
    static Result<AtomicFile> create(const std::filesystem::path& target);
    // Служебное имя, которое может появиться в каталоге во время записи.
    static bool is_temporary_name(std::string_view name) noexcept;

    AtomicFile(AtomicFile&& other) noexcept;
    AtomicFile& operator=(AtomicFile&& other) noexcept;
    AtomicFile(const AtomicFile&) = delete;
    AtomicFile& operator=(const AtomicFile&) = delete;
    ~AtomicFile();

    Status write(std::string_view data);
    Status commit();
    // Проверка после flush/close, непосредственно перед публикацией. create_only
    // публикует без перезаписи; иначе существование цели проверяется перед заменой. published остаётся
    // true и при ошибке синхронизации каталога после успешной публикации.
    // kErrorPublicationUnknown требует отдельной проверки цели/backup.
    Status commit_checked(bool create_only, const std::function<Status()>& check, bool& published);
    // Наблюдение за известной публикацией после уборки временного имени, до fsync.
    // Сбор метаданных не откладывается до потенциально долгой синхронизации каталога.
    Status commit_checked(bool create_only, const std::function<Status()>& check, bool& published,
                          const std::function<void()>& on_published);

    // Куда в итоге будут записаны данные (после разрешения символьных ссылок).
    const std::filesystem::path& target() const noexcept { return target_; }

private:
    AtomicFile() = default;
    void abort() noexcept;

    std::filesystem::path target_;
    std::filesystem::path temp_;
#ifdef _WIN32
    std::intptr_t fd_ = -1;
#else
    int fd_ = -1;
#endif
};

inline constexpr int kErrorConflict = -7;
inline constexpr int kErrorWriteCancelled = -8;
inline constexpr int kErrorPublicationUnknown = -9;
struct WriteOutcome {
    bool published = false;
    std::optional<Error> error;
};
// Только фоновый вызов. expected отсутствует для создания; для замены обязателен
// точный исходный текст. Последняя компонента не может быть символьной ссылкой.
// Проверка версии перед rename не является CAS относительно сторонних писателей.
WriteOutcome write_file_checked(const std::filesystem::path& path, std::string_view text,
    const std::optional<std::string>& expected, const std::function<bool()>& cancelled);

// Каталог пользовательской конфигурации b3ed (не создаётся):
// Linux: $XDG_CONFIG_HOME/b3ed или ~/.config/b3ed; Windows: %APPDATA%/b3ed.
// nullopt, если ни одна из переменных окружения не задана.
std::optional<std::filesystem::path> config_dir();
// Каталог состояния b3ed — то, что не настройки, но должно пережить перезапуск
// (сессия, несохранённые правки; не создаётся): Linux — $XDG_STATE_HOME/b3ed или
// ~/.local/state/b3ed; Windows: %LOCALAPPDATA%/b3ed. nullopt — переменные не заданы.
std::optional<std::filesystem::path> state_dir();
// Домашний каталог пользователя ("~" в путях).
std::optional<std::filesystem::path> home_dir();

// Время последнего изменения файла (для перезагрузки конфигов при изменении).
std::optional<std::filesystem::file_time_type> modification_time(const std::filesystem::path& path);

// Непрозрачная версия обычного файла по метаданным: идентичность, размер, mtime,
// время изменения метаданных. Проверка не читает содержимое и не учитывает atime.
// nullopt — файла нет; ошибка доступа/необычный тип — Error. Симлинки разрешаются.
// Версию можно хранить в сессии и сравнивать после перезапуска на той же платформе.
Result<std::optional<std::string>> file_revision(const std::filesystem::path& path);

// Только фоновый вызов. Сверяет SHA-256 обычного файла потоково, с отменой между
// кусками и проверкой метаданных до/после чтения. nullopt — содержимое/версия
// изменились. Ошибки I/O не принимаются за совпадение. Симлинки разрешаются.
Result<std::optional<std::string>> verified_file_revision(const std::filesystem::path& path,
                                                          std::string_view expected,
                                                          const std::function<bool()>& cancelled);

// ---- операции с файлами дерева проекта
// Код ошибки «цель уже существует» (у операций, которые ничего не перезаписывают).
inline constexpr int kErrorExists = -2;
// Создать пустой файл; уже есть — ошибка kErrorExists (O_EXCL / CREATE_NEW — без гонки).
Status create_new_file(const std::filesystem::path& path);
// Переименовать или переместить файл/каталог, не перезаписывая: цель есть — ошибка
// kErrorExists (с renameat2 — атомарно; POSIX fallback — проверка перед rename).
Status rename_no_replace(const std::filesystem::path& from, const std::filesystem::path& to);
// Переместить в корзину: Linux — по спецификации freedesktop (корзина в $XDG_DATA_HOME или
// $раздел/.Trash-$uid для файлов на другом разделе; восстанавливается из файлового
// менеджера); Windows — системная корзина через IFileOperation.
Status move_to_trash(const std::filesystem::path& path);

// Удобная обёртка: записать data в path атомарно.
Status write_file_atomic(const std::filesystem::path& path, std::string_view data);

// Исключительная блокировка файла между процессами (сессию ведёт одно окно b3ed).
// Держится, пока жив объект; если процесс упал, ОС снимает её сама — «зависших»
// блокировок не бывает. Файл создаётся при необходимости и не удаляется.
// Linux: flock(LOCK_EX | LOCK_NB); Windows: LockFileEx.
class FileLock {
public:
    // Ошибка с кодом kLockBusy — блокировку держит другой процесс.
    static constexpr int kLockBusy = -1;
    static Result<FileLock> try_lock(const std::filesystem::path& path);

    FileLock(FileLock&& other) noexcept;
    FileLock& operator=(FileLock&& other) noexcept;
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    ~FileLock();

private:
    FileLock() = default;
    void release() noexcept;
#ifdef _WIN32
    std::intptr_t fd_ = -1;
#else
    int fd_ = -1;
#endif
};

}  // namespace b3ed::fs
