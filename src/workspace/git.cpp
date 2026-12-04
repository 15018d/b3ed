// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/git.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <utility>

#include "core/document.hpp"
#include "core/log.hpp"
#include "platform/fs.hpp"
#include "platform/process.hpp"

namespace b3ed::git {
namespace {

constexpr std::size_t kMaxFileBytes = std::size_t{16} << 20U;  // больше — без отметок и blame
constexpr std::string_view kNoCommit = "0000000000000000000000000000000000000000";

// git с безопасными для чужого репозитория настройками, в каталоге root.
platform::ProcessOptions git_command(const std::filesystem::path& root, std::vector<std::string> args) {
    std::vector<std::string> argv{"git", "--no-optional-locks", "-c", "core.fsmonitor=false", "-c",
                                  "core.quotepath=false"};
    argv.insert(argv.end(), std::make_move_iterator(args.begin()), std::make_move_iterator(args.end()));
    return {.argv = std::move(argv),
            .cwd = root,
            .env = {{"GIT_TERMINAL_PROMPT", "0"}, {"GIT_OPTIONAL_LOCKS", "0"}, {"LC_ALL", "C"}}};
}

// Путь файла относительно корня — так, как его понимает git (прямые слэши).
std::string repo_path(const std::filesystem::path& file, const std::filesystem::path& root) {
    return fs::to_generic_utf8(file.lexically_normal().lexically_relative(root.lexically_normal()));
}

std::int64_t to_int(std::string_view s) {
    std::int64_t v = 0;
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}

}  // namespace

std::optional<std::filesystem::path> find_root(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path p = std::filesystem::absolute(path, ec).lexically_normal();
    if (!std::filesystem::is_directory(p, ec)) p = p.parent_path();
    for (;;) {
        if (std::filesystem::exists(p / ".git", ec)) return p;
        const std::filesystem::path up = p.parent_path();
        if (up == p || up.empty()) return std::nullopt;
        p = up;
    }
}

std::vector<BlameLine> parse_blame(std::string_view porcelain, std::size_t line_count) {
    std::vector<BlameLine> out(line_count);
    std::vector<std::pair<std::string, BlameLine>> commits;  // уже встреченные (метаданные — только у первой строки)
    BlameLine* current = nullptr;
    std::size_t final_line = 0;
    std::size_t start = 0;
    while (start < porcelain.size()) {
        std::size_t nl = porcelain.find('\n', start);
        if (nl == std::string_view::npos) nl = porcelain.size();
        const std::string_view line = porcelain.substr(start, nl - start);
        start = nl + 1;
        if (line.starts_with('\t')) {  // содержимое строки — конец записи
            if (current && final_line >= 1 && final_line <= line_count) out[final_line - 1] = *current;
            continue;
        }
        if (line.size() >= 40 && line.find(' ') == 40) {  // "<хеш> <исх.> <итог.> [число]"
            const std::string hash(line.substr(0, 40));
            const std::string_view rest = line.substr(41);
            const std::size_t sp = rest.find(' ');
            final_line = static_cast<std::size_t>(to_int(rest.substr(sp + 1, rest.find(' ', sp + 1) - sp - 1)));
            auto it = std::ranges::find(commits, hash, &decltype(commits)::value_type::first);
            if (it == commits.end()) {
                BlameLine b;
                b.commit = hash;
                b.uncommitted = hash == kNoCommit;
                commits.emplace_back(hash, std::move(b));
                it = std::prev(commits.end());
            }
            current = &it->second;
            continue;
        }
        if (!current) continue;
        if (line.starts_with("author ")) current->author = std::string(line.substr(7));
        else if (line.starts_with("author-time ")) current->time = to_int(line.substr(12));
        else if (line.starts_with("summary ")) current->summary = std::string(line.substr(8));
    }
    return out;
}

std::vector<std::pair<std::string, FileStatus>> parse_status(std::string_view z) {
    std::vector<std::pair<std::string, FileStatus>> out;
    std::size_t start = 0;
    while (start < z.size()) {
        std::size_t end = z.find('\0', start);
        if (end == std::string_view::npos) end = z.size();
        const std::string_view entry = z.substr(start, end - start);
        start = end + 1;
        if (entry.size() < 4) continue;
        const char x = entry[0];
        const char y = entry[1];
        std::string path(entry.substr(3));
        FileStatus st = FileStatus::kModified;
        if (x == '?' && y == '?') {
            st = FileStatus::kUntracked;
        } else if (x == '!' && y == '!') {
            st = FileStatus::kIgnored;
        } else if (x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D')) {
            st = FileStatus::kConflict;
        } else if (x == 'A') {
            st = FileStatus::kAdded;
        } else if (y == 'D' || (x == 'D' && y == ' ')) {
            st = FileStatus::kDeleted;
        }
        if (x == 'R' || x == 'C') {  // переименование: следом — старый путь
            const std::size_t old_end = z.find('\0', start);
            start = old_end == std::string_view::npos ? z.size() : old_end + 1;
            st = FileStatus::kAdded;
        }
        out.emplace_back(std::move(path), st);
    }
    return out;
}

std::string relative_time(std::int64_t then, std::int64_t now) {
    const std::int64_t s = std::max<std::int64_t>(0, now - then);
    struct Unit {
        std::int64_t seconds;
        std::string_view name;
    };
    static constexpr Unit kUnits[] = {{31536000, "year"}, {2592000, "month"}, {604800, "week"},
                                      {86400, "day"},     {3600, "hour"},     {60, "minute"}};
    for (const Unit& u : kUnits) {
        if (s >= u.seconds) {
            const std::int64_t n = s / u.seconds;
            return std::format("{} {}{} ago", n, u.name, n == 1 ? "" : "s");
        }
    }
    return "just now";
}

// ------------------------------------------------------------------ GitService

GitService::GitService(std::function<void()> wake)
    : wake_(std::move(wake)) {}

GitService::~GitService() {
    thread_.request_stop();
    cv_.notify_all();
}

void GitService::push(Request r) {
    {
        const std::scoped_lock lock(mutex_);
        // Тот же вид запроса для того же файла — новый заменяет ждущий.
        const auto same = [&](const Request& q) {
            if (q.index() != r.index()) return false;
            if (const auto* a = std::get_if<BaseRequest>(&q)) return a->buffer == std::get<BaseRequest>(r).buffer;
            if (const auto* a = std::get_if<BlameRequest>(&q)) return a->buffer == std::get<BlameRequest>(r).buffer;
            return std::get<StatusRequest>(q).root == std::get<StatusRequest>(r).root;
        };
        std::erase_if(queue_, same);
        queue_.push_back(std::move(r));
        if (!thread_.joinable()) {
            thread_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
            B3ED_DEBUG("git: worker started");
        }
    }
    cv_.notify_one();
}

void GitService::request_base(std::uint64_t buffer, const std::filesystem::path& file, DiffBase base) {
    push(BaseRequest{buffer, file, base});
}

void GitService::request_blame(std::uint64_t buffer, const std::filesystem::path& file, TextSnapshot text,
                               LineEnding line_ending, std::uint64_t version) {
    push(BlameRequest{buffer, file, std::move(text), line_ending, version});
}

void GitService::request_status(const std::filesystem::path& root) { push(StatusRequest{root}); }

GitService::Results GitService::take() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(results_, Results{});
}

void GitService::run(const std::stop_token& stop) {
    for (;;) {
        Request r;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, stop, [this] { return !queue_.empty(); });
            if (stop.stop_requested()) return;
            r = std::move(queue_.front());
            queue_.pop_front();
        }
        execute(r, stop);
        if (wake_) wake_();
    }
}

void GitService::execute(const Request& r, const std::stop_token& stop) {
    const auto run_git = [&](const std::filesystem::path& root, std::vector<std::string> args,
                             std::string_view input = {}) -> std::optional<platform::ProcessOutput> {
        auto out = platform::run_process(git_command(root, std::move(args)), input, stop);
        if (!out) {
            const std::scoped_lock lock(mutex_);
            if (out.error().code == platform::kErrorNotFound && !reported_missing_) {
                reported_missing_ = true;
                results_.error = "git is not installed: change markers and blame are off";
            }
            return std::nullopt;
        }
        return std::move(*out);
    };

    if (const auto* base = std::get_if<BaseRequest>(&r)) {
        BaseResult result{.buffer = base->buffer, .text = std::nullopt};
        if (const auto root = find_root(base->file)) {
            const std::string spec = (base->base == DiffBase::kHead ? "HEAD:" : ":") + repo_path(base->file, *root);
            if (auto out = run_git(*root, {"show", spec}); out && out->exit_code == 0 && out->out.size() <= kMaxFileBytes)
                result.text = Document::from_bytes(std::move(out->out)).text().text();  // как при загрузке файла
        }
        const std::scoped_lock lock(mutex_);
        results_.bases.push_back(std::move(result));
    } else if (const auto* blame = std::get_if<BlameRequest>(&r)) {
        BlameResult result{.buffer = blame->buffer, .version = blame->version, .lines = {}};
        if (const auto root = find_root(blame->file); root && blame->text.size() <= kMaxFileBytes) {
            // Текст — в формате файла (переводы строк), иначе git сочтёт изменёнными все строки.
            std::string input;
            input.reserve(blame->text.size());
            const std::string_view eol = line_ending_chars(blame->line_ending);
            blame->text.for_each_chunk(0, blame->text.size(), [&](std::string_view chunk) {
                for (const char c : chunk) {
                    if (c == '\n') {
                        input += eol;
                    } else {
                        input.push_back(c);
                    }
                }
                return true;
            });
            if (auto out = run_git(*root, {"blame", "--porcelain", "--no-textconv", "--contents", "-", "--",
                                           repo_path(blame->file, *root)},
                                   input);
                out && out->exit_code == 0)
                result.lines = parse_blame(out->out, blame->text.line_count());
        }
        const std::scoped_lock lock(mutex_);
        results_.blames.push_back(std::move(result));
    } else if (const auto* status = std::get_if<StatusRequest>(&r)) {
        StatusResult result{.root = status->root, .entries = {}};
        if (auto out = run_git(status->root, {"status", "--porcelain=v1", "-z", "--untracked-files=normal",
                                              "--ignored=traditional"});
            out && out->exit_code == 0)
            result.entries = parse_status(out->out);
        const std::scoped_lock lock(mutex_);
        results_.statuses.push_back(std::move(result));
    }
}

}  // namespace b3ed::git
