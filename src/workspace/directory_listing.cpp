// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/directory_listing.hpp"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

#include "core/operation_slot.hpp"
#include "platform/file_watcher.hpp"
#include "platform/fs.hpp"

namespace b3ed {
namespace {
std::atomic<std::size_t>& active_listings() {
    static std::atomic<std::size_t> count{0};
    return count;
}
constexpr std::size_t kMaxListings = 4;
constexpr auto kRetry = std::chrono::milliseconds(500);
}  // namespace

struct DirectoryListing::State {
    std::mutex mutex;
    std::condition_variable cv;
    std::atomic<bool> stopped{false};
    std::atomic<std::uint64_t> generation{0};
    PathQuery query;
    bool requested = false;
    bool dirty = true;
    bool changed = false;
    bool unavailable = false;
    std::uint64_t published = 0;
    std::shared_ptr<const Snapshot> snapshot;
    std::function<void()> wake;
    Read read;
};

DirectoryListing::DirectoryListing(FileFilter filter, std::function<void()> wake, Read read)
    : state_(std::make_shared<State>()) {
    state_->wake = std::move(wake);
    state_->read = read ? std::move(read) : [filter = std::move(filter)](
        const std::filesystem::path& dir, const std::function<bool()>& cancelled) {
        return list_directory(dir, filter, {
            .cancelled = cancelled,
            .max_entries = 10000,
            .max_bytes = std::size_t{8} << 20U,
        });
    };
    auto slot = acquire_operation_slot(active_listings(), kMaxListings);
    if (!slot) {
        state_->unavailable = true;
        return;
    }
    std::thread([state = state_, slot = std::move(slot)] { run(state); }).detach();
}

DirectoryListing::~DirectoryListing() {
    const std::scoped_lock lock(state_->mutex);
    state_->stopped = true;
    state_->wake = {};
    state_->cv.notify_all();
}

void DirectoryListing::request(PathQuery query) {
    const std::scoped_lock lock(state_->mutex);
    if (state_->requested && state_->query.dir == query.dir && state_->query.name == query.name) return;
    state_->dirty = state_->dirty || state_->query.dir != query.dir;
    state_->query = std::move(query);
    state_->requested = true;
    ++state_->generation;
    if (state_->unavailable) {
        auto snapshot = std::make_shared<Snapshot>();
        snapshot->query = state_->query;
        snapshot->error = "Too many pending directory reads; reopen this dialog later";
        state_->snapshot = std::move(snapshot);
        state_->published = state_->generation.load();
    }
    state_->cv.notify_all();
}

bool DirectoryListing::poll() {
    const std::scoped_lock lock(state_->mutex);
    return std::exchange(state_->changed, false);
}

std::shared_ptr<const DirectoryListing::Snapshot> DirectoryListing::snapshot() const {
    const std::scoped_lock lock(state_->mutex);
    if (state_->published != state_->generation.load()) return {};
    return state_->snapshot;
}

void DirectoryListing::run(const std::shared_ptr<State>& state) {
    platform::FileWatcher watcher([weak = std::weak_ptr(state)] {
        if (const auto s = weak.lock()) {
            const std::scoped_lock lock(s->mutex);
            if (s->stopped) return;
            s->dirty = true;
            ++s->generation;
            s->changed = true;
            s->cv.notify_all();
            if (s->wake) s->wake();
        }
    });
    std::filesystem::path watched;
    bool watching = false;
    std::uint64_t processed = 0;
    std::vector<DirEntry> entries;
    std::string error;
    for (;;) {
        PathQuery query;
        std::uint64_t generation = 0;
        bool read = false;
        {
            std::unique_lock lock(state->mutex);
            const auto ready = [&] {
                return state->stopped || (state->requested && state->generation.load() != processed);
            };
            if (watching || !state->requested) {
                state->cv.wait(lock, ready);
            } else if (!state->cv.wait_for(lock, kRetry, ready)) {
                state->dirty = true;
                ++state->generation;
            }
            if (state->stopped) return;
            query = state->query;
            generation = state->generation.load();
            read = std::exchange(state->dirty, false);
        }
        const auto cancelled = [&] {
            return state->stopped || state->generation.load() != generation;
        };
        if (watched != query.dir || !watching) {
            if (watching) watcher.unwatch(watched);
            watched = query.dir;
            watching = watcher.watch(watched);
        }
        (void)watcher.take_changes();  // повторно разрешить уведомление наблюдателя
        if (cancelled()) {
            if (read) {
                const std::scoped_lock lock(state->mutex);
                state->dirty = true;
            }
            continue;
        }
        if (read) {
            auto result = state->read(query.dir, cancelled);
            if (cancelled()) {
                const std::scoped_lock lock(state->mutex);
                state->dirty = true;  // перечитать, если запрос поменялся во время чтения
                continue;
            }
            entries.clear();
            error.clear();
            if (result) {
                entries = std::move(*result);
            } else {
                error = result.error().message;
                if (result.error().code != 0) {
                    if (watching) watcher.unwatch(watched);
                    watching = false;
                }
            }
        }
        std::error_code ec;
        const bool exists = !query.name.empty() &&
            std::filesystem::exists(query.dir / fs::from_utf8(query.name), ec);
        auto snapshot = std::make_shared<Snapshot>(Snapshot{query, entries, error, exists});
        {
            const std::scoped_lock lock(state->mutex);
            if (cancelled()) continue;
            processed = generation;
            state->published = generation;
            state->snapshot = std::move(snapshot);
            state->changed = true;
            if (state->wake) state->wake();
        }
    }
}
}  // namespace b3ed
