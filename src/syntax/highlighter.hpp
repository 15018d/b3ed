// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Подсветка синтаксиса документа на tree-sitter.
//
// Разбор — в фоновом потоке (SyntaxService: один поток на приложение): правка в UI
// стоит микросекунды, даже если файл огромный. Как это устроено:
//  * правка документа → TSInputEdit: сразу применяется к дереву, которое видит UI
//    (подсветка сдвигается вместе с текстом, без мигания), и уходит в очередь разбора
//    вместе со снапшотом текста (снапшоты неизменяемы — их можно читать из потока);
//  * поток применяет правки к своему дереву и разбирает инкрементально; пришла новая
//    правка во время разбора — разбор отменяется и начинается с новым текстом;
//  * готовое дерево (копия — деревья tree-sitter делят узлы, копии безопасны в разных
//    потоках) забирает UI в poll(), если с тех пор не было правок.
// Раскраска видимого диапазона — запрос highlights.scm по дереву UI (styles()).

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "core/document.hpp"
#include "core/signal.hpp"
#include "core/text_style.hpp"
#include "syntax/language.hpp"
#include "syntax/embedded.hpp"
#include "syntax/symbols.hpp"

struct TSTree;
struct TSQueryCursor;
struct TSInputEdit;

namespace b3ed::syntax {

class SyntaxService {
public:
    // notify — из потока разбора, когда готово новое дерево (обычно Platform::wake).
    explicit SyntaxService(std::function<void()> notify);
    SyntaxService(const SyntaxService&) = delete;
    SyntaxService& operator=(const SyntaxService&) = delete;
    SyntaxService(SyntaxService&&) = delete;
    SyntaxService& operator=(SyntaxService&&) = delete;
    ~SyntaxService();

    struct Job;  // состояние разбора одного документа (общее для UI и потока)

private:
    friend class Highlighter;
    void submit(const std::shared_ptr<Job>& job);
    void run(const std::stop_token& stop);

    std::function<void()> notify_;
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::deque<std::shared_ptr<Job>> queue_;
    std::jthread worker_;  // последним: останавливается первым
};

class Highlighter final : public TextStyler {
public:
    Highlighter(SyntaxService& service, std::shared_ptr<const Language> language, std::shared_ptr<Document> doc,
                 bool collect_symbols = false);
    Highlighter(const Highlighter&) = delete;
    Highlighter& operator=(const Highlighter&) = delete;
    Highlighter(Highlighter&&) = delete;
    Highlighter& operator=(Highlighter&&) = delete;
    ~Highlighter() override;

    const Language& language() const noexcept { return *language_; }
    // Забрать готовый разбор (UI-поток). true — раскраска изменилась.
    bool poll();
    // Подождать готовый разбор не дольше timeout (при открытии файла: обычный файл
    // успевает — первый кадр сразу в цвете; огромный не задерживает открытие). true — готов.
    bool wait_ready(std::chrono::milliseconds timeout);
    // Есть ли разобранное дерево (до первого разбора раскраски нет).
    bool ready() const noexcept { return tree_ != nullptr; }
    bool symbols_current() const noexcept { return symbols_current_; }
    const SymbolIndex& symbols() const noexcept { return symbols_; }

    // ---- TextStyler
    void styles(const TextSnapshot& text, std::size_t start, std::size_t end, std::vector<StyleSpan>& out) override;
    std::uint64_t revision() const noexcept override { return revision_; }

private:
    void on_change(const DocumentChange& change);
    void enqueue(const TextSnapshot& text, const TSInputEdit* edit = nullptr);

    SyntaxService* service_;
    std::shared_ptr<const Language> language_;
    std::shared_ptr<Document> doc_;
    std::shared_ptr<SyntaxService::Job> job_;
    TSTree* tree_ = nullptr;  // дерево UI: последний разбор + правки после него
    std::vector<EmbeddedTree> embedded_;
    TSQueryCursor* cursor_ = nullptr;
    std::uint64_t version_ = 0;  // счётчик правок (сверяется с версией разбора)
    std::uint64_t revision_ = 1;
    SymbolIndex symbols_;
    bool symbols_current_ = false;
    bool bounded_query_ = false;
    std::vector<std::uint8_t> paint_;  // буфер раскраски по байтам (переиспользуется)
    Connection doc_changed_;           // последним: отписывается первым
};

}  // namespace b3ed::syntax
