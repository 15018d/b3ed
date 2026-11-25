// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Поиск по снимку документа вне UI: один работник и только последний запрос.
// Владелец проверяет поколение, документ, версию и выделение перед применением.
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

#include "core/find.hpp"

namespace b3ed {
class DocumentSearch {
public:
    enum class Mode { kHighlights, kNext, kPrevious, kSelections, kReplaceNext, kReplaceAll };
    static constexpr std::size_t kMaxReplacements = 100000;
    static constexpr std::size_t kMaxReplacementBytes = std::size_t{32} << 20U;
    struct Request {
        FindQuery query;
        TextSnapshot text;
        Mode mode = Mode::kHighlights;
        std::size_t from = 0;
        std::size_t limit = 10000;
        // NOLINTBEGIN(readability-redundant-member-init): умолчания для коротких запросов
        std::string replacement = {};
        TextRange selection = {};
        std::optional<std::vector<TextRange>> scope = std::nullopt;
        // NOLINTEND(readability-redundant-member-init)
    };
    struct Reply {
        std::uint64_t generation = 0;
        std::vector<TextRange> matches;
        std::optional<TextRange> selected;
        bool truncated = false;
        std::optional<Error> error;
        std::vector<TextReplacement> edits;
    };

    explicit DocumentSearch(std::function<void()> notify);
    ~DocumentSearch();
    DocumentSearch(const DocumentSearch&) = delete;
    DocumentSearch& operator=(const DocumentSearch&) = delete;
    DocumentSearch(DocumentSearch&&) = delete;
    DocumentSearch& operator=(DocumentSearch&&) = delete;
    std::uint64_t start(Request request);
    void cancel();
    std::optional<Reply> take();

private:
    struct Job {
        Request request;
        std::stop_token stop;
        std::uint64_t generation;
    };
    void work(const std::stop_token& stop);
    static Reply search(const Job& job);
    std::function<void()> notify_;
    std::stop_source cancellation_;
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::uint64_t generation_ = 0;
    std::optional<Job> pending_;
    std::optional<Reply> ready_;
    std::jthread worker_;
};
}  // namespace b3ed
