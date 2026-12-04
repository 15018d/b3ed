// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/project_search.hpp"

#include <algorithm>
#include <chrono>
#include <unordered_set>
#include <utility>

#include "core/document.hpp"
#include "core/log.hpp"
#include "core/utf8.hpp"
#include "platform/content_digest.hpp"
#include "platform/fs.hpp"
#include "workspace/ignore_files.hpp"

namespace b3ed {
namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

bool has_glob(std::string_view s) {
    return s.find_first_of("*?") != std::string_view::npos;
}

bool matches_any(const std::vector<std::string>& patterns, std::string_view name) {
    return std::ranges::any_of(patterns, [&](const auto& p) { return glob_match(p, name); });
}

bool includes_file(const SearchScope& scope, std::string_view name) {
    return scope.include.empty() || matches_any(scope.include, name);
}

// Диагностика занимает одну строку и не позволяет необычному имени подделать вывод.
std::string diagnostic_text(std::string_view text, std::size_t limit) {
    std::string result;
    std::size_t position = 0;
    constexpr std::string_view kHex = "0123456789abcdef";
    while (position < text.size()) {
        const auto decoded = utf8::decode(text, position);
        std::string next;
        if (decoded.cp == '\n') {
            next = "\\n";
        } else if (decoded.cp == '\r') {
            next = "\\r";
        } else if (decoded.cp == '\t') {
            next = "\\t";
        } else if (decoded.cp < 32 || decoded.cp == 127) {
            next = "\\x";
            next += kHex[static_cast<std::size_t>(decoded.cp) / 16];
            next += kHex[static_cast<std::size_t>(decoded.cp) % 16];
        } else {
            utf8::append(next, decoded.cp);
        }
        if (result.size() + next.size() > limit - 3) break;
        result += next;
        position += decoded.len;
    }
    if (position != text.size()) result += "...";
    return result;
}

enum class IssueReason { kError, kBinary, kLarge, kOther };

void report_issue(ProjectSearch::Stats& stats, std::vector<ProjectSearch::Issue>& issues,
                  const std::filesystem::path& path, IssueReason reason, std::string_view message) {
    const bool error = reason == IssueReason::kError;
    switch (reason) {
        case IssueReason::kError:
            ++stats.errors;
            break;
        case IssueReason::kBinary:
            ++stats.skipped_binary;
            break;
        case IssueReason::kLarge:
            ++stats.skipped_large;
            break;
        case IssueReason::kOther:
            ++stats.skipped_other;
            break;
    }
    ProjectSearch::Issue issue{
        .path = diagnostic_text(fs::to_utf8(path), 1024),
        .message = diagnostic_text(message, 512),
        .error = error,
    };
    if (issues.size() < ProjectSearch::kMaxIssues) {
        issues.push_back(std::move(issue));
    } else {
        ++stats.omitted_issues;
        // Ошибка чтения важнее очередного ожидаемо пропущенного бинарного файла.
        if (error) {
            const auto replace = std::ranges::find(issues, false, &ProjectSearch::Issue::error);
            if (replace != issues.end()) *replace = std::move(issue);
        }
    }
}

std::optional<FileHits> search_file(const Finder& finder, const std::filesystem::path& path,
                                    const std::map<std::filesystem::path, TextSnapshot>& open,
                                    const std::stop_token& stop, ProjectSearch::Stats& stats,
                                    std::vector<ProjectSearch::Issue>& issues, bool preview) {
    if (stop.stop_requested()) return std::nullopt;
    if (stats.hits >= ProjectSearch::kMaxHits) {
        stats.truncated = true;
        return std::nullopt;
    }
    FileHits fh{path, {}};
    bool truncated = false;
    TextSnapshot text;
    if (const auto it = open.find(path); it != open.end()) {
        text = it->second;
    } else {
        auto bytes = fs::read_file_bounded(path, ProjectSearch::kMaxFileSize,
                                           [&stop] { return stop.stop_requested(); });
        if (stop.stop_requested()) return std::nullopt;
        if (!bytes) {
            if (bytes.error().code == fs::kErrorTooLarge)
                report_issue(stats, issues, path, IssueReason::kLarge,
                             "File exceeds the 32 MiB read limit");
            else if (bytes.error().code == fs::kErrorNotRegular)
                report_issue(stats, issues, path, IssueReason::kOther, "Not a regular file");
            else
                report_issue(stats, issues, path, IssueReason::kError,
                             "Cannot read file: " + bytes.error().message);
            return std::nullopt;
        }
        if (preview) {
            auto digest = fs::content_digest(*bytes);
            if (!digest) {
                report_issue(stats, issues, path, IssueReason::kError, digest.error().message);
                return std::nullopt;
            }
            fh.disk_digest = std::move(*digest);
        }
        LoadInfo info;
        const auto document = Document::from_bytes(std::move(*bytes), &info, native_line_ending(),
                                                   [&] { return stop.stop_requested(); });
        if (stop.stop_requested()) return std::nullopt;
        if (!document) {
            report_issue(stats, issues, path, IssueReason::kError, document.error().message);
            return std::nullopt;
        }
        if (info.binary) {
            report_issue(stats, issues, path, IssueReason::kBinary, "Binary file skipped");
            return std::nullopt;
        }
        if (preview && info.lossy) {
            report_issue(stats, issues, path, IssueReason::kOther, "Cannot decode without loss");
            return std::nullopt;
        }
        text = document->snapshot();
    }
    auto hits = ProjectSearch::search_text(finder, text, ProjectSearch::kMaxHits - stats.hits,
                                           &truncated, stop);
    if (stop.stop_requested()) return std::nullopt;
    if (!hits) {
        report_issue(stats, issues, path, IssueReason::kError,
                     "Cannot search file: " + hits.error().message);
        return std::nullopt;
    }
    fh.hits = std::move(*hits);
    ++stats.files_searched;
    stats.truncated = stats.truncated || truncated;
    if (fh.hits.empty()) return std::nullopt;
    ++stats.files_matched;
    stats.hits += fh.hits.size();
    return fh;
}

// Обход каталога отделён от публикации порций и поиска в снимках документов.
void search_directory(
    const std::filesystem::path& root, const SearchScope& scope, const std::stop_token& stop,
    const std::map<std::filesystem::path, TextSnapshot>& open,
    std::unordered_set<std::filesystem::path>& visited_directories, const bool& truncated,
    const std::function<void(const std::filesystem::path&)>& visit_file,
    const std::function<void(const std::filesystem::path&, IssueReason, std::string_view)>&
        report) {
    std::error_code ec;
    IgnoreFiles ignores([&] { return stop.stop_requested(); },
                        [&](const auto& path, auto message) {
                            report(path, IssueReason::kError,
                                   "Cannot apply .gitignore: " + std::string(message));
                        });
    IgnoreFiles::Scope root_rules;
    auto base = scope.project_root;
    const auto relative = root.lexically_relative(base);
    if (base.empty() || relative.empty() || *relative.begin() == "..") base = root;
    if (scope.filter.respect_gitignore && ignores.root(base, root, root_rules)) return;
    struct Directory {
        std::filesystem::path path;
        IgnoreFiles::Scope rules;
    };
    std::vector<Directory> dirs{{root, root_rules}};
    for (std::size_t next = 0; next < dirs.size() && !truncated; ++next) {
        if (stop.stop_requested()) return;
        const auto dir = dirs[next];
        auto directory = dir.path.lexically_normal();
        if (!directory.has_filename()) directory = directory.parent_path();
        if (!visited_directories.insert(std::move(directory)).second) continue;
        std::vector<std::filesystem::path> files;
        std::filesystem::directory_iterator it(dir.path, ec);
        if (ec) {
            report(dir.path, IssueReason::kError, "Cannot read directory: " + ec.message());
            continue;
        }
        const auto rules = scope.filter.respect_gitignore && next != 0
                               ? ignores.enter(dir.path, dir.rules)
                               : dir.rules;
        const std::filesystem::directory_iterator end;
        while (it != end) {
            if (stop.stop_requested()) return;
            const auto entry = *it;
            it.increment(ec);
            if (ec)
                report(dir.path, IssueReason::kError,
                       "Cannot continue directory traversal: " + ec.message());
            std::error_code type_ec;
            const auto status = entry.status(type_ec);
            const bool is_dir = !type_ec && std::filesystem::is_directory(status);
            const std::string name = fs::to_utf8(entry.path().filename());
            if (scope.filter.excluded(name, is_dir) || matches_any(scope.exclude, name)) continue;
            if (scope.filter.respect_gitignore && ignores.excluded(rules, entry.path(), is_dir))
                continue;
            if (type_ec) {
                if (includes_file(scope, name))
                    report(entry.path(), IssueReason::kError,
                           "Cannot inspect entry: " + type_ec.message());
                continue;
            }
            if (is_dir) {
                const bool is_link = entry.is_symlink(type_ec);
                if (type_ec) {
                    report(entry.path(), IssueReason::kError,
                           "Cannot inspect directory: " + type_ec.message());
                } else if (is_link) {
                    report(entry.path(), IssueReason::kOther, "Directory symlink not followed");
                } else {
                    dirs.push_back({entry.path(), rules});
                }
            } else if (includes_file(scope, name)) {
                if (std::filesystem::is_regular_file(status) || open.contains(entry.path()))
                    files.push_back(entry.path());
                else
                    report(entry.path(), IssueReason::kOther, "Not a regular file");
            }
        }
        // Внутри каталога — по имени: результаты в предсказуемом порядке.
        std::ranges::sort(files, [](const auto& a, const auto& b) {
            return natural_compare(fs::to_utf8(a.filename()), fs::to_utf8(b.filename())) < 0;
        });
        for (const auto& f : files) {
            if (stop.stop_requested()) return;
            if (truncated) break;
            visit_file(f);
        }
    }
}

}  // namespace

SearchScope parse_where(std::string_view where, const std::filesystem::path& project_root,
                        FileFilter filter) {
    SearchScope scope;
    scope.project_root = project_root;
    scope.filter = std::move(filter);
    std::size_t pos = 0;
    while (pos <= where.size()) {
        const std::size_t comma = std::min(where.find(',', pos), where.size());
        std::string_view item = trim(where.substr(pos, comma - pos));
        pos = comma + 1;
        if (item.empty()) continue;
        if (item.front() == '-') {
            item = trim(item.substr(1));
            while (!item.empty() && item.back() == '/')
                item.remove_suffix(1);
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

Result<std::vector<LineHit>> ProjectSearch::search_text(const Finder& finder,
                                                        const TextSnapshot& text, std::size_t limit,
                                                        bool* truncated,
                                                        const std::stop_token& stop) {
    auto matches = finder.find_all(text, {0, text.size()}, limit, truncated, stop);
    if (!matches) return matches.error();
    return line_hits(text, *matches);
}

ProjectSearch::ProjectSearch(std::function<void()> notify)
    : notify_(std::move(notify)) {}

ProjectSearch::~ProjectSearch() {
    cancel();
    worker_.request_stop();
    cv_.notify_all();
}

void ProjectSearch::work(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        std::optional<Job> job;
        {
            std::unique_lock lock(mutex_);
            if (!cv_.wait(lock, stop, [this] { return pending_.has_value(); })) return;
            job = std::exchange(pending_, std::nullopt);
        }
        if (!job) continue;
        run(job->finder, job->scope, job->open, job->stop, job->generation, job->replacement_preview);
    }
}

void ProjectSearch::cancel() {
    cancellation_.request_stop();
    const std::scoped_lock lock(mutex_);
    ready_generation_ = ++generation_;
    pending_.reset();
    ready_.clear();
    stats_ = {};
    running_ = false;
}

void ProjectSearch::start(Finder finder, SearchScope scope,
                          std::map<std::filesystem::path, TextSnapshot> open, bool replacement_preview) {
    cancel();
    cancellation_ = std::stop_source{};
    {
        const std::scoped_lock lock(mutex_);
        pending_.emplace(std::move(finder), std::move(scope), std::move(open),
                         cancellation_.get_token(), generation_, replacement_preview);
    }
    running_ = true;
    if (!worker_.joinable()) {
        worker_ = std::jthread([this](const std::stop_token& stop) { work(stop); });
        B3ED_DEBUG("project search: worker started");
    }
    cv_.notify_one();
}

std::vector<FileHits> ProjectSearch::take(Stats* stats) {
    const std::scoped_lock lock(mutex_);
    if (stats) *stats = stats_;
    if (stats_.done) running_ = false;
    return std::exchange(ready_, {});
}

void ProjectSearch::publish(std::uint64_t generation, FileHits hits, const Stats& stats,
                            bool flush) {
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
                        const std::map<std::filesystem::path, TextSnapshot>& open,
                        const std::stop_token& stop, std::uint64_t generation, bool replacement_preview) {
    using Clock = std::chrono::steady_clock;
    Stats stats;
    std::vector<Issue> issues;
    // Корни Where могут повторяться и пересекаться. Учитываем и неудачные чтения,
    // чтобы повторный обход не дублировал диагностику и не расходовал лимит совпадений.
    std::unordered_set<std::filesystem::path> visited_files;
    std::unordered_set<std::filesystem::path> visited_directories;
    const auto report = [&](const std::filesystem::path& path, IssueReason reason,
                            std::string_view message) {
        report_issue(stats, issues, path, reason, message);
    };
    auto last_flush = Clock::now();
    const auto visit_file = [&](const std::filesystem::path& path) {
        if (!visited_files.insert(path.lexically_normal()).second) return;
        if (auto hits = search_file(finder, path, open, stop, stats, issues, replacement_preview)) {
            // Порции — не чаще ~20 раз в секунду: UI не тонет в мелких обновлениях.
            const bool flush = Clock::now() - last_flush > std::chrono::milliseconds(50);
            if (flush) last_flush = Clock::now();
            publish(generation, std::move(*hits), stats, flush);
        }
    };

    for (const auto& root : scope.roots) {
        if (stop.stop_requested()) return;
        if (stats.truncated) break;
        std::error_code ec;
        const auto root_status = std::filesystem::status(root, ec);
        if (open.contains(root) || (!ec && std::filesystem::is_regular_file(root_status))) {
            visit_file(root);
            continue;
        }
        if (ec) {
            report(root, IssueReason::kError, "Cannot inspect search root: " + ec.message());
            continue;
        }
        if (!std::filesystem::exists(root_status)) {
            report(root, IssueReason::kError, "Search root does not exist");
            continue;
        }
        if (!std::filesystem::is_directory(root_status)) {
            report(root, IssueReason::kOther, "Not a regular file or directory");
            continue;
        }
        search_directory(root, scope, stop, open, visited_directories, stats.truncated, visit_file,
                         report);
    }
    // Папки нет (и Where пуст) — ищем по открытым файлам. Иначе открытые файлы, которых
    // обход не встретил, исключены (Where, настройки) — их не трогаем.
    if (scope.roots.empty()) {
        for (const auto& [path, text] : open) {
            if (stop.stop_requested()) return;
            if (stats.truncated) break;
            const std::string name = fs::to_utf8(path.filename());
            if (includes_file(scope, name) && !matches_any(scope.exclude, name)) visit_file(path);
        }
    }
    if (stop.stop_requested()) return;
    std::ranges::stable_sort(issues, {}, [](const Issue& issue) { return !issue.error; });
    stats.issues = std::move(issues);
    stats.done = true;
    FileHits completion;
    publish(generation, std::move(completion), stats, true);
}

}  // namespace b3ed
