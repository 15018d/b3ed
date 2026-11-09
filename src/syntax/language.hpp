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

struct TSLanguage;
struct TSQuery;
struct TSQueryMatch;

namespace b3ed::syntax {

struct LanguageSpec {
    std::string_view id;    // "cpp" — для настроек и команды Set Syntax
    std::string_view name;  // "C++" — для людей
    std::string_view scope;  // "source.c++" — область, как в Sublime (контекст "selector")
    std::vector<std::string_view> extensions;  // без точки, нижний регистр
    std::vector<std::string_view> filenames;   // точные имена (".bashrc", "PKGBUILD")
    std::vector<std::string_view> interpreters;  // для shebang: "python3", "bash"
    const TSLanguage* (*grammar)() = nullptr;
    std::vector<std::string_view> highlight_queries;  // склеиваются по порядку; позже — главнее
};

class Language {
public:
    Language(const LanguageSpec& spec);  // компилирует запросы
    Language(const Language&) = delete;
    Language& operator=(const Language&) = delete;
    Language(Language&&) = delete;
    Language& operator=(Language&&) = delete;
    ~Language();

    const LanguageSpec& spec() const noexcept { return *spec_; }
    const TSLanguage* grammar() const noexcept { return grammar_; }
    const TSQuery* query() const noexcept { return query_; }  // nullptr — запрос не скомпилировался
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

    const LanguageSpec* spec_;
    const TSLanguage* grammar_;
    TSQuery* query_ = nullptr;
    std::string error_;
    std::vector<std::optional<Style>> capture_styles_;
    std::vector<std::vector<Predicate>> predicates_;  // по номеру шаблона
};

// Встроенные языки.
class Languages {
public:
    static Languages& builtin();

    const std::vector<LanguageSpec>& specs() const noexcept { return specs_; }
    // Скомпилированный язык (лениво, потокобезопасно); nullptr — нет такого.
    // Компиляция запроса — десятки миллисекунд (C++): при запуске её начинают заранее в
    // фоне (prewarm), пока создаётся окно, — к открытию файла она уже готова.
    const Language* get(std::string_view id);
    // Язык файла: ассоциации пользователя (шаблон имени → id), точное имя, расширение,
    // shebang первой строки. nullopt — обычный текст.
    std::optional<std::string_view> detect(const std::filesystem::path& path, std::string_view first_line,
                                           const std::vector<std::pair<std::string, std::string>>& associations = {}) const;

private:
    Languages();
    std::vector<LanguageSpec> specs_;
    std::mutex mutex_;
    std::vector<std::pair<std::string_view, std::unique_ptr<Language>>> compiled_;
};

}  // namespace b3ed::syntax
