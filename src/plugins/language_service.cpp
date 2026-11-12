// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/language_service.hpp"
#include <utility>

namespace b3ed::plugins {
LanguageService::LanguageService(std::function<void()> wake)
    : wake_(std::move(wake)), worker_([this](const std::stop_token& stop) { run(stop); }) {}
LanguageService::~LanguageService() { worker_.request_stop(); condition_.notify_all(); }
void LanguageService::submit(std::shared_ptr<const Catalog> owner, std::shared_ptr<const LanguageCatalog> previous) {
    const std::scoped_lock lock(mutex_);
    pending_ = Job{++sequence_, std::move(owner), std::move(previous)};
    ready_.reset(); condition_.notify_all();
}
std::optional<LanguageService::Ready> LanguageService::take() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(ready_, std::nullopt);
}
void LanguageService::run(const std::stop_token& stop) {
    for (;;) {
        std::optional<Job> job;
        {
            std::unique_lock lock(mutex_);
            if (!condition_.wait(lock, stop, [&] { return pending_.has_value(); })) return;
            job = std::exchange(pending_, std::nullopt);
        }
        if (!job || !job->owner) continue;
        auto result = prepare_languages(*job->owner, job->previous,
            [&] { return stop.stop_requested() || sequence_ != job->sequence; });
        {
            const std::scoped_lock lock(mutex_);
            if (stop.stop_requested() || sequence_ != job->sequence) continue;
            ready_ = Ready{std::move(job->owner), std::move(result)};
        }
        if (wake_) wake_();
    }
}
}  // namespace b3ed::plugins
