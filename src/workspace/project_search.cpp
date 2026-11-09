// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/project_search.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

#include "platform/fs.hpp"
#include "workspace/document_file.hpp"

namespace b3ed {
namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

bool has_glob(std::string_view s) { return s.find_first_of("*?") != std::string_view::npos; }

}  // namespace

SearchScope parse_where(std::string_view where, const std::filesystem::path& project_root, FileFilter filter) {
    SearchScope scope;
    scope.filter = std::move(filter);
    std::size_t pos = 0;
    while (pos <= where.size()) {
        const std::size_t comma = std::min(where.find(',', pos), where.size());
        std::string_view item = trim(where.substr(pos, comma - pos));
        pos = comma + 1;
        if (item.empty()) continue;
        if (item.front() == '-') {
            item = trim(item.substr(1));
            while (!item.empty() && (item.back() == '/' || item.back() == '\\')) item.remove_suffix(1);
            if (!item.empty()) scope.exclude.emplace_back(item);
        } else if (has_glob(item)) {
            scope.include.emplace_back(item);
        } else {
            std::filesystem::path p = fs::from_utf8(item);
            if (p.is_relative()) p = project_root / p;
            scope.roots.push_back(p.lexically_normal());
        }
    }
    if (scope.roots.empty() && !project_root.empty()) scope.roots.push_back(project_root);
    return scope;
}

std::vector<LineHit> ProjectSearch::search_text(const Finder& finder, const TextSnapshot& text, std::size_t limit,
                                                bool* truncated) {
    auto matches = finder.find_all(text, {0, text.size()}, limit, truncated);
    if (!matches) return {};  // сбой сопоставления (лимиты PCRE2) — файл пропускается
    return line_hits(text, *matches);
}

void ProjectSearch::cancel() {
    if (cancelled_) cancelled_->store(true);
    if (worker_.joinable()) worker_.join();
    worker_ = {};
    running_ = false;
}

void ProjectSearch::start(Finder finder, SearchScope scope, std::map<std::filesystem::path, TextSnapshot> open) {
    cancel();
    const std::uint64_t generation = ++generation_;
    {
        const std::scoped_lock lock(mutex_);
        ready_.clear();
        ready_generation_ = generation;
        stats_ = {};
    }
    running_ = true;
    cancelled_ = std::make_shared<std::atomic<bool>>(false);
    worker_ = std::jthread([this, finder = std::move(finder), scope = std::move(scope), open = std::move(open),
                            cancelled = cancelled_, generation] { run(finder, scope, open, *cancelled, generation); });
}

std::vector<FileHits> ProjectSearch::take(Stats* stats) {
    const std::scoped_lock lock(mutex_);
    if (stats) *stats = stats_;
    if (stats_.done) running_ = false;
    return std::exchange(ready_, {});
}

void ProjectSearch::publish(std::uint64_t generation, FileHits hits, const Stats& stats, bool flush) {
    bool notify = false;
    {
        const std::scoped_lock lock(mutex_);
        if (generation != ready_generation_) return;  // устаревший поиск
        if (!hits.hits.empty()) ready_.push_back(std::move(hits));
        stats_ = stats;
        notify = flush;
    }
    if (notify && notify_) notify_();
}

void ProjectSearch::run(const Finder& finder, const SearchScope& scope,
                        const std::map<std::filesystem::path, TextSnapshot>& open, const std::atomic<bool>& cancelled,
                        std::uint64_t generation) {
    using Clock = std::chrono::steady_clock;
    Stats stats;
    auto last_flush = Clock::now();
    const auto included = [&](const std::string& name) {
        return scope.include.empty() || std::ranges::any_of(scope.include, [&](const auto& p) { return glob_match(p, name); });
    };
    const auto excluded = [&](const std::string& name) {
        return std::ranges::any_of(scope.exclude, [&](const auto& p) { return glob_match(p, name); });
    };

    const auto search_file = [&](const std::filesystem::path& path) {
        if (stats.hits >= kMaxHits) {
            stats.truncated = true;
            return;
        }
        FileHits fh{path, {}};
        bool truncated = false;
        if (const auto it = open.find(path); it != open.end()) {
            fh.hits = search_text(finder, it->second, kMaxHits - stats.hits, &truncated);
        } else {
            std::error_code ec;
            const auto size = std::filesystem::file_size(path, ec);
            if (ec || size > kMaxFileSize) return;
            auto loaded = load_document(path);
            if (!loaded || loaded->info.binary) return;
            fh.hits = search_text(finder, loaded->document.text(), kMaxHits - stats.hits, &truncated);
        }
        ++stats.files_searched;
        stats.truncated = stats.truncated || truncated;
        if (fh.hits.empty()) return;
        ++stats.files_matched;
        stats.hits += fh.hits.size();
        // Порции — не чаще ~20 раз в секунду: UI не тонет в мелких обновлениях.
        const bool flush = Clock::now() - last_flush > std::chrono::milliseconds(50);
        if (flush) last_flush = Clock::now();
        publish(generation, std::move(fh), stats, flush);
    };

    for (const auto& root : scope.roots) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(root, ec)) {
            search_file(root);
            continue;
        }
        std::vector<std::filesystem::path> dirs{root};
        for (std::size_t next = 0; next < dirs.size(); ++next) {
            std::vector<std::filesystem::path> files;
            std::filesystem::directory_iterator it(dirs[next], std::filesystem::directory_options::skip_permission_denied, ec);
            if (ec) continue;
            for (const std::filesystem::directory_iterator end; it != end; it.increment(ec)) {
                if (ec) break;
                if (cancelled.load(std::memory_order_relaxed)) return;
                std::error_code type_ec;
                const bool is_link = it->is_symlink(type_ec);
                const bool is_dir = it->is_directory(type_ec);
                if (type_ec) continue;
                const std::string name = fs::to_utf8(it->path().filename());
                if (scope.filter.excluded(name, is_dir) || excluded(name)) continue;
                if (is_dir) {
                    if (!is_link) dirs.push_back(it->path());
                } else if (included(name)) {
                    files.push_back(it->path());
                }
            }
            // Внутри каталога — по имени: результаты в предсказуемом порядке.
            std::ranges::sort(files, [](const auto& a, const auto& b) {
                return natural_compare(fs::to_utf8(a.filename()), fs::to_utf8(b.filename())) < 0;
            });
            for (const auto& f : files) {
                if (cancelled.load(std::memory_order_relaxed)) return;
                search_file(f);
            }
        }
    }
    // Папки нет (и Where пуст) — ищем по открытым файлам. Иначе открытые файлы, которых
    // обход не встретил, исключены (Where, настройки) — их не трогаем.
    if (scope.roots.empty()) {
        for (const auto& [path, text] : open) {
            if (cancelled.load(std::memory_order_relaxed)) return;
            const std::string name = fs::to_utf8(path.filename());
            if (included(name) && !excluded(name)) search_file(path);
        }
    }
    stats.done = true;
    publish(generation, {}, stats, true);
}

}  // namespace b3ed
