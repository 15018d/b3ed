// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Поиск по файлам (Find in Files) в фоновом потоке. Результаты приходят порциями по
// мере нахождения (UI показывает их сразу), поиск отменяется новым запуском.
//
// Открытые файлы ищутся по тексту в памяти (с несохранёнными правками) — снапшоты
// неизменяемы и безопасны для чтения из потока. Бинарные и огромные файлы пропускаются.
// Работник создаётся при первом start(), затем переиспользуется.

#include <condition_variable>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "core/find.hpp"
#include "workspace/file_filter.hpp"

namespace b3ed {

// Где искать (поле Where): через запятую — каталоги, шаблоны имён ("*.cpp") и
// исключения ("-*.min.js", "-build/"). Пусто — вся папка проекта.
struct SearchScope {
    std::vector<std::filesystem::path> roots;  // абсолютные
    std::vector<std::string> include;          // шаблоны имени файла (пусто — все)
    std::vector<std::string> exclude;          // шаблоны имени файла или каталога
    std::filesystem::path project_root;        // база правил .gitignore для Where-подкаталогов
    FileFilter filter;                         // исключения из настроек
};
// Разобрать поле Where относительно папки проекта.
SearchScope parse_where(std::string_view where, const std::filesystem::path& project_root, FileFilter filter);

struct FileHits {
    std::filesystem::path path;
    std::vector<LineHit> hits;
    std::string disk_digest = {};  // SHA-256 исходных байтов для предпросмотра замены
};

class ProjectSearch {
public:
    static constexpr std::size_t kMaxFileSize = std::size_t{32} << 20;
    static constexpr std::size_t kMaxHits = 100000;
    static constexpr std::size_t kMaxIssues = 64;
    struct Issue {
        std::string path;  // ограниченный UTF-8, управляющие символы экранированы
        std::string message;
        bool error = false;
    };

    explicit ProjectSearch(std::function<void()> notify);
    ProjectSearch(const ProjectSearch&) = delete;
    ProjectSearch& operator=(const ProjectSearch&) = delete;
    ProjectSearch(ProjectSearch&&) = delete;
    ProjectSearch& operator=(ProjectSearch&&) = delete;
    ~ProjectSearch();

    struct Stats {
        std::size_t files_searched = 0;  // только успешно завершённые поиски по файлу
        std::size_t files_matched = 0;
        std::size_t hits = 0;
        std::size_t skipped_binary = 0;
        std::size_t skipped_large = 0;
        std::size_t skipped_other = 0;  // специальные файлы и ссылки на каталоги
        std::size_t errors = 0;         // чтение, обход, метаданные или сопоставление
        std::size_t omitted_issues = 0;
        std::vector<Issue> issues;  // пояснения добавляются только при завершении
        bool truncated = false;  // упёрлись в kMaxHits
        bool done = false;
    };

    // open — тексты открытых файлов (путь → снапшот): ищем в них, а не на диске.
    void start(Finder finder, SearchScope scope, std::map<std::filesystem::path, TextSnapshot> open,
               bool replacement_preview = false);
    void cancel();
    bool running() const noexcept { return running_; }
    // Новые результаты с прошлого вызова (UI-поток) и текущая статистика.
    std::vector<FileHits> take(Stats* stats = nullptr);

    // Поиск в одном тексте: ошибка сопоставления/отмена сохраняется как ошибка.
    static Result<std::vector<LineHit>> search_text(const Finder& finder, const TextSnapshot& text,
                                                    std::size_t limit, bool* truncated,
                                                    const std::stop_token& stop = {});

private:
    void run(const Finder& finder, const SearchScope& scope,
             const std::map<std::filesystem::path, TextSnapshot>& open, const std::stop_token& stop,
             std::uint64_t generation, bool replacement_preview);
    void publish(std::uint64_t generation, FileHits hits, const Stats& stats, bool flush);

    struct Job {
        Finder finder;
        SearchScope scope;
        std::map<std::filesystem::path, TextSnapshot> open;
        std::stop_token stop;
        std::uint64_t generation;
        bool replacement_preview;
    };
    void work(const std::stop_token& stop);

    std::function<void()> notify_;
    std::stop_source cancellation_;
    std::uint64_t generation_ = 0;
    bool running_ = false;

    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::optional<Job> pending_;
    std::uint64_t ready_generation_ = 0;
    std::vector<FileHits> ready_;
    Stats stats_;
    std::jthread worker_;  // уничтожается до очереди и мьютекса
};

}  // namespace b3ed
