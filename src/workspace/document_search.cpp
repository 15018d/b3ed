// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/document_search.hpp"

#include <limits>
#include <utility>

#include "core/find_scope.hpp"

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
namespace {
std::vector<TextRange> search_ranges(const DocumentSearch::Request& request) {
    if (!request.scope) return {{0, request.text.size()}};
    std::vector<TextRange> ranges;
    for (const auto& r : *request.scope)
        if (r.start < r.end && r.start < request.text.size())
            ranges.push_back({r.start, std::min(r.end, request.text.size())});
    return FindScope(std::move(ranges)).ranges();
}
Result<std::optional<TextRange>> scoped_match(const Finder& finder,
                                              const DocumentSearch::Request& request,
                                              const std::vector<TextRange>& ranges, bool forward,
                                              const std::stop_token& stop) {
    const auto visit = [&](TextRange range, std::size_t from) {
        return forward ? finder.find_next(request.text, from, false, stop, range)
                       : finder.find_prev(request.text, from, false, stop, range);
    };
    for (std::size_t i = 0; i < ranges.size(); ++i) {
        const auto r = forward ? ranges[i] : ranges[ranges.size() - 1 - i];
        if ((forward && r.end <= request.from) || (!forward && r.start >= request.from)) continue;
        auto match = visit(r, request.from);
        if (!match || match->has_value()) return match;
    }
    for (std::size_t i = 0; i < ranges.size(); ++i) {
        const auto r = forward ? ranges[i] : ranges[ranges.size() - 1 - i];
        auto match = visit(r, forward ? r.start : r.end);
        if (!match || match->has_value()) return match;
    }
    return std::optional<TextRange>{};
}
}  // namespace
DocumentSearch::Reply DocumentSearch::search(const Job& job) {
    Reply reply;
    reply.generation = job.generation;
    const auto& request = job.request;
    const auto finder = Finder::create(request.query);
    if (!finder) {
        reply.error = finder.error();
        return reply;
    }
    const auto ranges = search_ranges(request);
    if (request.mode == Mode::kReplaceNext || request.mode == Mode::kReplaceAll) {
        const bool single = request.mode == Mode::kReplaceNext;
        std::size_t bytes = 0;
        for (const auto range : ranges) {
            if (single &&
                (request.selection.start < range.start || request.selection.end > range.end))
                continue;
            if (single) {
                const auto match = finder->find_next(request.text, request.selection.start, false,
                                                     job.stop, range);
                if (!match) {
                    reply.error = match.error();
                    break;
                }
                if (!*match || **match != request.selection) continue;
            }
            auto edits =
                finder->plan_replace(request.text, request.replacement,
                                     {single ? request.selection.start : range.start, range.end},
                                     single ? 1 : kMaxReplacements + 1 - reply.edits.size(),
                                     job.stop, kMaxReplacementBytes - bytes);
            if (!edits) {
                reply.error = edits.error();
                break;
            }
            if (single && (edits->size() != 1 || edits->front().range != request.selection))
                continue;
            for (auto& edit : *edits) {
                bytes += edit.text.size();
                reply.edits.push_back(std::move(edit));
            }
            if (reply.edits.size() > kMaxReplacements) {
                reply.error = Error{0, "Too many replacements (limit: 100000)"};
                break;
            }
            if (single) break;
        }
        if (reply.error) reply.edits.clear();
    } else if (request.mode == Mode::kHighlights || request.mode == Mode::kSelections) {
        if (request.limit == 0) return reply;
        for (const auto range : ranges) {
            bool truncated = false;
            const auto remaining = request.limit - reply.matches.size();
            const auto limit =
                remaining == std::numeric_limits<std::size_t>::max() ? remaining : remaining + 1;
            auto matches = finder->find_all(request.text, range, limit, &truncated, job.stop);
            if (!matches) {
                reply.error = matches.error();
                reply.matches.clear();
                break;
            }
            for (const auto match : *matches) {
                if (reply.matches.size() == request.limit) {
                    reply.truncated = true;
                    break;
                }
                reply.matches.push_back(match);
            }
            if (reply.truncated || truncated) {
                reply.truncated = true;
                break;
            }
        }
    } else {
        const auto match =
            scoped_match(*finder, request, ranges, request.mode == Mode::kNext, job.stop);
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
