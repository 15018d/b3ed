// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "syntax/highlighter.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <utility>
#include "packages/registry.hpp"
#include "core/log.hpp"

namespace b3ed::syntax {
namespace {

constexpr std::size_t kMaxPaintRange = std::size_t{2} << 20;  // раскрашиваем не больше 2 МБ за раз

TSPoint point_at(const TextSnapshot& text, std::size_t offset) {
    const std::size_t line = text.line_of_offset(offset);
    return {static_cast<std::uint32_t>(line), static_cast<std::uint32_t>(offset - text.line_start(line))};
}

// Чтение текста для парсера кусками piece tree — без копии документа.
const char* read_snapshot(void* payload, std::uint32_t byte, TSPoint /*point*/, std::uint32_t* bytes_read) {
    const auto* text = static_cast<const TextSnapshot*>(payload);
    const TextSnapshot::Chunk chunk = text->chunk_at(byte);
    if (chunk.data.empty()) {
        *bytes_read = 0;
        return "";
    }
    const std::string_view rest = chunk.data.substr(byte - chunk.start);
    *bytes_read = static_cast<std::uint32_t>(rest.size());
    return rest.data();
}

struct Candidate {
    std::uint32_t start;
    std::uint32_t end;
    std::uint32_t pattern;
    Style style;
    std::size_t layer = 0;
};

}  // namespace

// --------------------------------------------------------------------- Job

struct SyntaxService::Job {
    std::shared_ptr<const Language> language;
    std::mutex mutex;
    // Ожидает разбора (под mutex):
    std::vector<TSInputEdit> edits;
    std::optional<TextSnapshot> text;
    std::uint64_t version = 0;
    bool queued = false;
    // Готовый результат (под mutex):
    TSTree* ready = nullptr;
    std::vector<EmbeddedTree> ready_embedded;
    SymbolIndex ready_symbols;
    bool collect_symbols = false;
    std::uint64_t ready_version = 0;
    std::condition_variable ready_cv;  // для wait_ready
    // Отмена текущего разбора: пришла новая правка или документ закрыт.
    std::atomic<bool> newer{false};
    std::atomic<bool> closed{false};
    // Только поток разбора:
    TSParser* parser = nullptr;
    TSTree* tree = nullptr;

    explicit Job(std::shared_ptr<const Language> lang, bool symbols)
        : language(std::move(lang)), collect_symbols(symbols) {}
    Job(const Job&) = delete;
    Job& operator=(const Job&) = delete;
    Job(Job&&) = delete;
    Job& operator=(Job&&) = delete;
    ~Job() {
        if (ready) ts_tree_delete(ready);
        if (tree) ts_tree_delete(tree);
        if (parser) ts_parser_delete(parser);
    }
};

// ----------------------------------------------------------- SyntaxService

SyntaxService::SyntaxService(std::function<void()> notify)
    : notify_(std::move(notify)), worker_([this](const std::stop_token& stop) { run(stop); }) {
    B3ED_DEBUG("syntax: parser worker started");
}

SyntaxService::~SyntaxService() {
    worker_.request_stop();
    cv_.notify_all();
}

void SyntaxService::submit(const std::shared_ptr<Job>& job) {
    {
        const std::scoped_lock lock(mutex_);
        queue_.push_back(job);
    }
    cv_.notify_one();
}

void SyntaxService::run(const std::stop_token& stop) {
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock lock(mutex_);
            if (!cv_.wait(lock, stop, [&] { return !queue_.empty(); })) return;
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        std::vector<TSInputEdit> edits;
        std::optional<TextSnapshot> text;
        std::uint64_t version = 0;
        {
            const std::scoped_lock lock(job->mutex);
            job->queued = false;
            edits = std::exchange(job->edits, {});
            text = std::exchange(job->text, std::nullopt);
            version = job->version;
            job->newer = false;
        }
        if (job->closed || !text) continue;
        if (!job->parser) {
            job->parser = ts_parser_new();
            ts_parser_set_language(job->parser, job->language->grammar());
        }
        for (const TSInputEdit& e : edits)
            if (job->tree) ts_tree_edit(job->tree, &e);

        const TSInput input{&*text, read_snapshot, TSInputEncodingUTF8, nullptr};
        struct Cancel {
            const Job* job;
            const std::stop_token* stop;
        } cancel{job.get(), &stop};
        TSParseOptions options{};
        options.payload = &cancel;
        options.progress_callback = [](TSParseState* state) {
            const auto* c = static_cast<const Cancel*>(state->payload);
            return c->job->newer.load(std::memory_order_relaxed) || c->job->closed.load(std::memory_order_relaxed) ||
                   c->stop->stop_requested();
        };
        TSTree* parsed = ts_parser_parse_with_options(job->parser, job->tree, input, options);
        if (!parsed) {
            // Отменён: дерево с применёнными правками остаётся основой следующего разбора.
            ts_parser_reset(job->parser);
            continue;
        }
        if (job->tree) ts_tree_delete(job->tree);
        job->tree = parsed;
        std::vector<EmbeddedTree> embedded;
        SymbolIndex symbols;
        if (job->collect_symbols) {
            auto collected = collect_symbols(*job->language, parsed, *text, [&] {
                return job->newer.load(std::memory_order_relaxed) || job->closed.load(std::memory_order_relaxed) || stop.stop_requested();
            });
            if (!collected) continue;
            symbols = std::move(*collected);
        }
        if (job->language->spec().package == "b3ed.markdown" && job->language->spec().id == "markdown") {
            auto parsed_embedded = parse_markdown_embeddings(parsed, *text, [&] {
                return job->newer.load(std::memory_order_relaxed) || job->closed.load(std::memory_order_relaxed) || stop.stop_requested();
            });
            if (!parsed_embedded) continue;
            embedded = std::move(*parsed_embedded);
        }
        {
            const std::scoped_lock lock(job->mutex);
            job->ready_embedded = std::move(embedded);
            job->ready_symbols = std::move(symbols);
            if (job->ready) ts_tree_delete(job->ready);
            job->ready = ts_tree_copy(parsed);
            job->ready_version = version;
        }
        job->ready_cv.notify_all();
        if (notify_) notify_();
    }
}

// ------------------------------------------------------------- Highlighter

Highlighter::Highlighter(SyntaxService& service, std::shared_ptr<const Language> language, std::shared_ptr<Document> doc, bool collect_symbols)
    : service_(&service), language_(std::move(language)), doc_(std::move(doc)),
      job_(std::make_shared<SyntaxService::Job>(language_, collect_symbols)), cursor_(ts_query_cursor_new()),
      bounded_query_(language_ && !language_->spec().package.empty() && !packages::builtin_registry().package(language_->spec().package)) {
    B3ED_VERIFY(language_);
    if (bounded_query_) ts_query_cursor_set_match_limit(cursor_, 4096);
    doc_changed_ = doc_->on_change().connect([this](const DocumentChange& c) { on_change(c); });
    enqueue(doc_->text());
}

Highlighter::~Highlighter() {
    doc_changed_ = {};
    job_->closed = true;  // поток бросит разбор и не возьмётся за задание
    if (tree_) ts_tree_delete(tree_);
    ts_query_cursor_delete(cursor_);
}

void Highlighter::enqueue(const TextSnapshot& text, const TSInputEdit* edit) {
    bool submit = false;
    {
        const std::scoped_lock lock(job_->mutex);
        // Правка, снимок и версия публикуются вместе: работник не должен забрать
        // правку от нового текста со снимком предыдущего запроса.
        if (edit) job_->edits.push_back(*edit);
        job_->text = TextSnapshot(text);  // O(1): копия корня, байты неизменяемы — читать из потока безопасно
        job_->version = version_;
        job_->newer = true;
        submit = !job_->queued;
        job_->queued = true;
    }
    if (submit) service_->submit(job_);
}

void Highlighter::on_change(const DocumentChange& c) {
    ++version_;
    symbols_current_ = false;
    symbols_ = {};
    TSInputEdit edit{};
    if (!c.changes.empty()) {
        // Изменения последовательны, но не обязаны идти слева направо: Document::apply
        // уведомляет справа налево, Undo разворачивает порядок, история склеивает пакеты.
        // Переносим конец уже охваченного диапазона через каждую следующую правку.
        const auto& first = c.changes.front();
        auto start = first.offset;
        auto old_end = first.offset + first.old_length;
        auto new_end = first.offset + first.new_length;
        for (const auto& change : c.changes.subspan(1)) {
            const auto removed_end = change.offset + change.old_length;
            if (removed_end > new_end) old_end += removed_end - new_end;
            new_end = std::max(new_end, removed_end) - change.old_length + change.new_length;
            start = std::min(start, change.offset);
        }
        TSInputEdit e{};
        e.start_byte = static_cast<std::uint32_t>(start);
        e.old_end_byte = static_cast<std::uint32_t>(old_end);
        e.new_end_byte = static_cast<std::uint32_t>(new_end);
        e.start_point = point_at(c.before, start);
        e.old_end_point = point_at(c.before, old_end);
        e.new_end_point = point_at(c.after, new_end);
        for (const auto& child : embedded_) ts_tree_edit(child.tree, &e);
        if (tree_) ts_tree_edit(tree_, &e);  // подсветка сдвигается сразу, до нового разбора
        edit = e;
    }
    enqueue(c.after, c.changes.empty() ? nullptr : &edit);
}

bool Highlighter::wait_ready(std::chrono::milliseconds timeout) {
    {
        std::unique_lock lock(job_->mutex);
        job_->ready_cv.wait_for(lock, timeout, [&] { return job_->ready && job_->ready_version == version_; });
    }
    return poll() || tree_ != nullptr;
}

bool Highlighter::poll() {
    TSTree* fresh = nullptr;
    {
        const std::scoped_lock lock(job_->mutex);
        if (!job_->ready) return false;
        if (job_->ready_version != version_) {
            // После этого разбора были правки — ждём следующего (он уже в очереди).
            ts_tree_delete(std::exchange(job_->ready, nullptr));
            job_->ready_embedded.clear();
            job_->ready_symbols = {};
            return false;
        }
        fresh = std::exchange(job_->ready, nullptr);
        embedded_ = std::move(job_->ready_embedded);
        symbols_ = std::move(job_->ready_symbols);
        symbols_current_ = job_->collect_symbols;
    }
    if (tree_) ts_tree_delete(tree_);
    tree_ = fresh;
    ++revision_;
    return true;
}

void Highlighter::styles(const TextSnapshot& text, std::size_t start, std::size_t end, std::vector<StyleSpan>& out) {
    out.clear();
    const TSQuery* query = language_->query();
    if (!tree_ || !query || end <= start) return;
    end = std::min({end, text.size(), start + kMaxPaintRange});

    std::vector<Candidate> found;
    const auto collect = [&](const Language& language, const TSTree* tree, std::size_t layer) {
        if (!language.query()) return;
        ts_query_cursor_set_byte_range(cursor_, static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(end));
        const auto root = ts_tree_root_node(tree);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4);
        const TSQueryCursorOptions options{
            .payload = &deadline,
            .progress_callback = [](TSQueryCursorState* state) {
                return std::chrono::steady_clock::now() >= *static_cast<const std::chrono::steady_clock::time_point*>(state->payload);
            },
        };
        if (bounded_query_) ts_query_cursor_exec_with_options(cursor_, language.query(), root, &options);
        else ts_query_cursor_exec(cursor_, language.query(), root);
        TSQueryMatch match;
        while (ts_query_cursor_next_match(cursor_, &match)) {
            if (bounded_query_ && (found.size() >= 8192 || std::chrono::steady_clock::now() >= deadline)) break;
            if (!language.predicates_hold(match, text)) continue;
            for (std::uint16_t i = 0; i < match.capture_count; ++i) {
                if (bounded_query_ && found.size() >= 8192) break;
                const auto style = language.capture_style(match.captures[i].index);
                if (!style) continue;
                const auto node = match.captures[i].node;
                found.push_back({ts_node_start_byte(node), ts_node_end_byte(node), match.pattern_index, *style, layer});
            }
        }
        if (bounded_query_) ts_query_cursor_exec(cursor_, language.query(), root);
    };
    collect(*language_, tree_, 0);
    for (const auto& child : embedded_) {
        const auto root = ts_tree_root_node(child.tree);
        if (ts_node_end_byte(root) > start && ts_node_start_byte(root) < end) collect(*child.language, child.tree, 1);
    }
    // Для одного узла главнее шаблон, что ПОЗЖЕ в запросе: запросы грамматик начинаются
    // с общих правил ((identifier) @variable) и уточняют их ниже (@constant, @function);
    // так же склеиваются файлы (C, затем C++). Вложенный узел перекрывает объемлющий.
    std::ranges::sort(found, [](const Candidate& a, const Candidate& b) {
        if (a.layer != b.layer) return a.layer < b.layer;
        if (a.start != b.start) return a.start < b.start;
        if (a.end != b.end) return a.end > b.end;
        return a.pattern > b.pattern;
    });
    paint_.assign(end - start, static_cast<std::uint8_t>(Style::kDefault));
    for (std::size_t i = 0; i < found.size(); ++i) {
        const Candidate& c = found[i];
        if (i > 0 && found[i - 1].layer == c.layer && found[i - 1].start == c.start && found[i - 1].end == c.end) continue;  // тот же узел
        const std::size_t a = std::max<std::size_t>(c.start, start);
        const std::size_t b = std::min<std::size_t>(c.end, end);
        if (a >= b) continue;
        std::fill(paint_.begin() + static_cast<std::ptrdiff_t>(a - start), paint_.begin() + static_cast<std::ptrdiff_t>(b - start),
                  static_cast<std::uint8_t>(c.style));
    }
    for (std::size_t i = 0; i < paint_.size();) {
        std::size_t j = i + 1;
        while (j < paint_.size() && paint_[j] == paint_[i]) ++j;
        if (paint_[i] != static_cast<std::uint8_t>(Style::kDefault))
            out.push_back({start + i, start + j, static_cast<Style>(paint_[i])});
        i = j;
    }
}

}  // namespace b3ed::syntax
