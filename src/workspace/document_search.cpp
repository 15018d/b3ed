// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/document_search.hpp"

#include <utility>

namespace b3ed {
DocumentSearch::DocumentSearch(std::function<void()> notify)
    : notify_(std::move(notify)), worker_([this](const std::stop_token& stop) { work(stop); }) {}
DocumentSearch::~DocumentSearch() {
    cancel();
    worker_.request_stop();
    cv_.notify_all();
}
void DocumentSearch::cancel() {
    cancellation_.request_stop();
    const std::scoped_lock lock(mutex_);
    ++generation_;
    pending_.reset();
    ready_.reset();
}
std::uint64_t DocumentSearch::start(Request request) {
    cancel();
    cancellation_ = std::stop_source{};
    const std::scoped_lock lock(mutex_);
    pending_.emplace(std::move(request), cancellation_.get_token(), generation_);
    cv_.notify_one();
    return generation_;
}
std::optional<DocumentSearch::Reply> DocumentSearch::take() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(ready_, std::nullopt);
}
DocumentSearch::Reply DocumentSearch::search(const Job& job) {
    Reply reply;
    reply.generation = job.generation;
    const auto& request = job.request;
    const auto finder = Finder::create(request.query);
    if (!finder) {
        reply.error = finder.error();
        return reply;
    }
    if (request.mode == Mode::kReplaceNext || request.mode == Mode::kReplaceAll) {
        const bool single = request.mode == Mode::kReplaceNext;
        if (single) {
            const auto match =
                finder->find_next(request.text, request.selection.start, false, job.stop);
            if (!match) {
                reply.error = match.error();
                return reply;
            }
            if (!*match || **match != request.selection) return reply;
        }
        auto edits =
            finder->plan_replace(request.text, request.replacement,
                                 {single ? request.selection.start : 0, request.text.size()},
                                 single ? 1 : kMaxReplacements + 1, job.stop, kMaxReplacementBytes);
        if (!edits)
            reply.error = edits.error();
        else if (edits->size() > kMaxReplacements)
            reply.error = Error{0, "Too many replacements (limit: 100000)"};
        else if (!single || (edits->size() == 1 && edits->front().range == request.selection))
            reply.edits = std::move(*edits);
    } else if (request.mode == Mode::kHighlights || request.mode == Mode::kSelections) {
        auto matches = finder->find_all(request.text, {0, request.text.size()}, request.limit,
                                        &reply.truncated, job.stop);
        if (matches)
            reply.matches = std::move(*matches);
        else
            reply.error = matches.error();
    } else {
        const auto match = request.mode == Mode::kNext
                               ? finder->find_next(request.text, request.from, true, job.stop)
                               : finder->find_prev(request.text, request.from, true, job.stop);
        if (match)
            reply.selected = *match;
        else
            reply.error = match.error();
    }
    return reply;
}
void DocumentSearch::work(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        std::optional<Job> job;
        {
            std::unique_lock lock(mutex_);
            if (!cv_.wait(lock, stop, [this] { return pending_.has_value(); })) return;
            job = std::exchange(pending_, std::nullopt);
        }
        if (!job) continue;
        auto reply = search(*job);
        {
            const std::scoped_lock lock(mutex_);
            if (job->stop.stop_requested() || reply.generation != generation_) continue;
            ready_ = std::move(reply);
        }
        if (notify_) notify_();
    }
}
}  // namespace b3ed
