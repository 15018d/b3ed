// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Отдельный загрузчик языков: I/O и компиляция запросов не задерживают Lua-команды или UI.
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include "plugins/languages.hpp"

namespace b3ed::plugins {
class LanguageService {
public:
    struct Ready {
        std::shared_ptr<const Catalog> owner;
        Result<std::shared_ptr<const LanguageCatalog>> catalog;
    };
    explicit LanguageService(std::function<void()> wake);
    ~LanguageService();
    LanguageService(const LanguageService&) = delete;
    LanguageService& operator=(const LanguageService&) = delete;
    LanguageService(LanguageService&&) = delete;
    LanguageService& operator=(LanguageService&&) = delete;
    void submit(std::shared_ptr<const Catalog> owner, std::shared_ptr<const LanguageCatalog> previous);
    std::optional<Ready> take();
private:
    struct Job {
        std::uint64_t sequence;
        std::shared_ptr<const Catalog> owner;
        std::shared_ptr<const LanguageCatalog> previous;
    };
    void run(const std::stop_token& stop);
    std::function<void()> wake_;
    std::atomic<std::uint64_t> sequence_{0};
    std::mutex mutex_;
    std::condition_variable_any condition_;
    std::optional<Job> pending_;
    std::optional<Ready> ready_;
    std::jthread worker_;
};
}  // namespace b3ed::plugins
