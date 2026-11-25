// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Языки для подсветки: грамматика tree-sitter, запросы подсветки (highlights.scm из
// репозитория грамматики), как распознавать файлы.
//
// Запросы компилируются лениво (при первом файле языка) и потом только читаются —
// их можно использовать из любого потока. Предикаты (#eq?, #match?, #any-of? и
// отрицания) tree-sitter оставляет приложению — вычисляются здесь.

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/piece_tree.hpp"
#include "core/regex.hpp"
#include "core/text_style.hpp"
#include "core/indent.hpp"
#include "core/comment_style.hpp"

struct TSLanguage;
struct TSQuery;
struct TSQueryMatch;

namespace b3ed::packages { class Registry; }

namespace b3ed::syntax {

using GrammarFactory = const TSLanguage* (*)();
struct GrammarResource {
    GrammarFactory factory = nullptr;
    // Владелец нативного модуля, если он не встроен. Живёт дольше скомпилированных запросов.
    std::shared_ptr<const void> owner;
};
struct LanguageResources {
    std::function<Result<GrammarResource>(std::string_view package, std::string_view resource)> grammar;
    std::function<Result<std::string>(std::string_view package, std::string_view resource)> query;
};

struct LanguageSpec {
    std::string package;
    std::string id;    // "cpp" — для настроек и команды Set Syntax
    std::string name;  // "C++" — для людей
    std::string scope;  // "source.c++" — область, как в Sublime (контекст "selector")
    std::vector<std::string> extensions;
    std::vector<std::string> filenames;
    std::vector<std::string> interpreters;
    GrammarFactory grammar = nullptr;
    std::vector<std::string> highlight_queries;  // позже — главнее
    std::shared_ptr<const void> grammar_owner;
    // NOLINTNEXTLINE(readability-redundant-member-init): совместимость агрегатных вызовов
    std::string line_comment = {};
    IndentSyntax indentation = IndentSyntax::None;
    // NOLINTNEXTLINE(readability-redundant-member-init): агрегаты в GCC
    BlockComment block_comment = {};
    // NOLINTNEXTLINE(readability-redundant-member-init): агрегаты в GCC
    std::vector<std::string> symbol_queries = {};
};

class Language {
public:
    Language(const LanguageSpec& spec);  // компилирует запросы
    Language(const Language&) = delete;
    Language& operator=(const Language&) = delete;
    Language(Language&&) = delete;
    Language& operator=(Language&&) = delete;
    ~Language();

    const LanguageSpec& spec() const noexcept { return spec_; }
    const TSLanguage* grammar() const noexcept { return grammar_; }
    const TSQuery* query() const noexcept { return query_; }  // nullptr — запрос не скомпилировался
    const TSQuery* symbol_query() const noexcept { return symbol_query_; }
    const std::string& error() const noexcept { return error_; }
    std::optional<Style> capture_style(std::uint32_t capture) const noexcept {
        return capture < capture_styles_.size() ? capture_styles_[capture] : std::nullopt;
    }
    // Выполнены ли предикаты шаблона для этого совпадения.
    bool predicates_hold(const TSQueryMatch& match, const TextSnapshot& text) const;

private:
    struct Predicate {
        enum class Op : std::uint8_t { kEq, kMatch, kAnyOf } op = Op::kEq;
        bool negate = false;
        std::uint32_t capture = 0;
        std::optional<std::uint32_t> other_capture;  // #eq? @a @b
        std::vector<std::string> values;             // строки (#eq?, #any-of?)
        std::shared_ptr<Regex> regex;                 // #match?
    };
    void parse_predicates();

    LanguageSpec spec_;
    const TSLanguage* grammar_;
    TSQuery* query_ = nullptr;
    TSQuery* symbol_query_ = nullptr;
    std::string error_;
    std::vector<std::optional<Style>> capture_styles_;
    std::vector<std::vector<Predicate>> predicates_;  // по номеру шаблона
};

// Встроенные языки.
class Languages {
public:
    static Languages& builtin();
    // Разрешает ресурсы целого снимка. Ошибка не публикует частичный каталог.
    static Result<std::unique_ptr<Languages>> create(const packages::Registry& registry, const LanguageResources& resources);

    const std::vector<LanguageSpec>& specs() const noexcept { return specs_; }
    // Скомпилированный язык (лениво, потокобезопасно); nullptr — нет такого.
    // Компиляция запроса — десятки миллисекунд (C++): при запуске её начинают заранее в
    // фоне (prewarm), пока создаётся окно, — к открытию файла она уже готова.
    std::shared_ptr<const Language> get(std::string_view id);
    // Язык файла: ассоциации пользователя (шаблон имени → id), точное имя, расширение,
    // shebang первой строки. nullopt — обычный текст.
    std::optional<std::string_view> detect(const std::filesystem::path& path, std::string_view first_line,
                                           const std::vector<std::pair<std::string, std::string>>& associations = {}) const;

private:
    explicit Languages(std::vector<LanguageSpec> specs);
    std::vector<LanguageSpec> specs_;
    std::mutex mutex_;
    std::vector<std::pair<std::string_view, std::shared_ptr<const Language>>> compiled_;
};

}  // namespace b3ed::syntax
