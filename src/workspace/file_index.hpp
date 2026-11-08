// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Индекс файлов папки проекта для Ctrl+P: обход в фоновом потоке (UI не ждёт даже на
// огромных репозиториях), с исключениями из настроек, без перехода по символическим
// ссылкам на каталоги (циклы), с потолком числа файлов.
//
// Поток сообщает о готовности через notify (обычно Platform::wake), UI забирает
// результат poll(). Новый rebuild() отменяет незаконченный обход.

#include <atomic>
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

    explicit FileIndex(std::function<void()> notify) : notify_(std::move(notify)) {}
    FileIndex(const FileIndex&) = delete;
    FileIndex& operator=(const FileIndex&) = delete;
    FileIndex(FileIndex&&) = delete;
    FileIndex& operator=(FileIndex&&) = delete;
    ~FileIndex() { cancel(); }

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

    std::jthread worker_;
    std::shared_ptr<std::atomic<bool>> cancelled_;
    std::mutex mutex_;
    std::optional<Result> ready_;
};

}  // namespace b3ed
