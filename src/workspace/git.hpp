// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Git — через установленную команду git (как в VS Code): те же версии формата, настройки и
// поведение, что и в терминале. Только чтение: исходный текст файла (индекс или HEAD) для
// отметок изменений, blame, статус файлов. Без веток, коммитов и прочего.
//
// Команды выполняются в фоновом потоке (GitService), по одной; новый запрос того же вида
// для того же файла заменяет ещё не выполненный. Результаты UI забирает в take(), поток
// будит цикл событий через wake.
//
// Безопасность: чужой репозиторий не должен выполнять команды через свой конфиг —
// core.fsmonitor выключается, blame — без textconv; --no-optional-locks — не мешать
// параллельному git в терминале (не трогать индекс).

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

#include "core/line_endings.hpp"
#include "core/piece_tree.hpp"

namespace b3ed::git {

// Корень репозитория для файла или каталога: ближайший предок с .git (каталог или файл —
// рабочее дерево worktree или подмодуль). Без запуска git.
std::optional<std::filesystem::path> find_root(const std::filesystem::path& path);

struct BlameLine {
    std::string commit;   // полный хеш
    std::string author;
    std::int64_t time = 0;  // секунды Unix (author-time)
    std::string summary;
    bool uncommitted = false;  // строка ещё не в коммите (изменена или новая)
};
// Разбор `git blame --porcelain`: строка результата на каждую строку файла (line_count).
std::vector<BlameLine> parse_blame(std::string_view porcelain, std::size_t line_count);

enum class FileStatus : std::uint8_t { kModified, kAdded, kUntracked, kIgnored, kConflict, kDeleted };
// Разбор `git status --porcelain=v1 -z`: путь относительно корня ("dir/" — весь каталог).
std::vector<std::pair<std::string, FileStatus>> parse_status(std::string_view porcelain_z);

// «3 days ago» — для подписи blame.
std::string relative_time(std::int64_t then, std::int64_t now);

enum class DiffBase : std::uint8_t { kIndex, kHead };

class GitService {
public:
    struct BaseResult {
        std::uint64_t buffer = 0;
        // Текст файла в git (внутреннее представление: '\n'); nullopt — файла там нет
        // (новый, не отслеживается) или git недоступен.
        std::optional<std::string> text;
    };
    struct BlameResult {
        std::uint64_t buffer = 0;
        std::uint64_t version = 0;  // версия документа, для которой посчитан blame
        std::vector<BlameLine> lines;
    };
    struct StatusResult {
        std::filesystem::path root;
        std::vector<std::pair<std::string, FileStatus>> entries;
    };
    struct Results {
        std::vector<BaseResult> bases;
        std::vector<BlameResult> blames;
        std::vector<StatusResult> statuses;
        std::string error;  // git не установлен и т. п. (сообщается один раз)
    };

    // Поток создаётся при первом запросе; одновременные первые запросы допустимы.
    explicit GitService(std::function<void()> wake);
    GitService(const GitService&) = delete;
    GitService& operator=(const GitService&) = delete;
    GitService(GitService&&) = delete;
    GitService& operator=(GitService&&) = delete;
    ~GitService();

    void request_base(std::uint64_t buffer, const std::filesystem::path& file, DiffBase base);
    // Blame текущего текста (с несохранёнными правками: git blame --contents -).
    void request_blame(std::uint64_t buffer, const std::filesystem::path& file, TextSnapshot text,
                       LineEnding line_ending, std::uint64_t version);
    void request_status(const std::filesystem::path& root);
    Results take();

private:
    struct BaseRequest {
        std::uint64_t buffer = 0;
        std::filesystem::path file;
        DiffBase base = DiffBase::kIndex;
    };
    struct BlameRequest {
        std::uint64_t buffer = 0;
        std::filesystem::path file;
        TextSnapshot text;
        LineEnding line_ending = LineEnding::LF;
        std::uint64_t version = 0;
    };
    struct StatusRequest {
        std::filesystem::path root;
    };
    using Request = std::variant<BaseRequest, BlameRequest, StatusRequest>;

    void push(Request r);
    void run(const std::stop_token& stop);
    void execute(const Request& r, const std::stop_token& stop);

    std::function<void()> wake_;
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::deque<Request> queue_;
    Results results_;
    bool reported_missing_ = false;
    std::jthread thread_;  // последним
};

}  // namespace b3ed::git
