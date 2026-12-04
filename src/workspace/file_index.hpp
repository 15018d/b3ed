// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Индекс файлов папки проекта для Ctrl+P: обход в фоновом потоке (UI не ждёт даже на
// огромных репозиториях), с исключениями из настроек, без перехода по символическим
// ссылкам на каталоги (циклы), с потолком числа файлов.
//
// Поток сообщает о готовности через notify (обычно Platform::wake), UI забирает
// результат poll(). Новый rebuild() отменяет незаконченный обход.
// Работник создаётся при первом rebuild() с непустым корнем, затем переиспользуется.

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "workspace/file_filter.hpp"

namespace b3ed {

class FileIndex {
public:
    static constexpr std::size_t kMaxFiles = 300000;

    using Scan = std::function<std::vector<std::string>(
        const std::filesystem::path&, const FileFilter&, const std::atomic<bool>&, bool&)>;
    explicit FileIndex(std::function<void()> notify, Scan scan = {});
    FileIndex(const FileIndex&) = delete;
    FileIndex& operator=(const FileIndex&) = delete;
    FileIndex(FileIndex&&) = delete;
    FileIndex& operator=(FileIndex&&) = delete;
    ~FileIndex();

    // Начать обход (прежний отменяется). Пустой root — очистить индекс.
    void rebuild(const std::filesystem::path& root, const FileFilter& filter);
    void cancel();
    // Забрать готовый результат (UI-поток). true — список изменился.
    bool poll();

    const std::filesystem::path& root() const noexcept { return root_; }
    // Пути относительно корня, разделитель '/', отсортированы.
    const std::vector<std::string>& files() const noexcept { return files_; }
    bool scanning() const noexcept { return scanning_; }
    bool truncated() const noexcept { return truncated_; }  // упёрлись в kMaxFiles

    // Обход синхронно (для тестов и фонового потока).
    static std::vector<std::string> scan(const std::filesystem::path& root, const FileFilter& filter,
                                         const std::atomic<bool>& cancelled, bool& truncated);

private:
    struct Result {
        std::uint64_t generation;
        std::vector<std::string> files;
        bool truncated;
    };

    std::function<void()> notify_;
    std::filesystem::path root_;
    std::vector<std::string> files_;
    bool scanning_ = false;
    bool truncated_ = false;
    std::uint64_t generation_ = 0;

    std::shared_ptr<std::atomic<bool>> cancelled_;
    std::mutex mutex_;
    struct Job {
        std::filesystem::path root;
        FileFilter filter;
        std::uint64_t generation;
        std::shared_ptr<std::atomic<bool>> cancelled;
    };
    void work(const std::stop_token& stop);
    Scan scan_;
    std::condition_variable_any cv_;
    std::optional<Job> pending_;
    std::optional<Result> ready_;
    std::jthread worker_;  // последний: общие данные переживают работника
};

}  // namespace b3ed
