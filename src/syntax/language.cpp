// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "syntax/language.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <format>

#include "core/fuzzy.hpp"
#include "core/log.hpp"
#include "platform/fs.hpp"
#include "workspace/file_filter.hpp"

// Грамматики (C ABI tree-sitter).
extern "C" {
const TSLanguage* tree_sitter_c();
const TSLanguage* tree_sitter_cpp();
const TSLanguage* tree_sitter_python();
const TSLanguage* tree_sitter_javascript();
const TSLanguage* tree_sitter_json();
const TSLanguage* tree_sitter_rust();
const TSLanguage* tree_sitter_bash();
const TSLanguage* tree_sitter_go();
const TSLanguage* tree_sitter_typescript();
const TSLanguage* tree_sitter_tsx();
}

// Запросы подсветки из репозиториев грамматик (встраиваются при сборке).
namespace b3ed::embedded {
extern const std::string_view query_c_highlights;
extern const std::string_view query_cpp_highlights;
extern const std::string_view query_python_highlights;
extern const std::string_view query_javascript_highlights;
extern const std::string_view query_javascript_jsx;
extern const std::string_view query_javascript_params;
extern const std::string_view query_json_highlights;
extern const std::string_view query_rust_highlights;
extern const std::string_view query_bash_highlights;
extern const std::string_view query_go_highlights;
extern const std::string_view query_typescript_highlights;
}  // namespace b3ed::embedded

namespace b3ed::syntax {
namespace {

std::string node_text(const TextSnapshot& text, TSNode node) {
    constexpr std::size_t kMaxPredicateText = 1024;  // предикаты — про имена, а не про мегабайты
    const std::uint32_t start = ts_node_start_byte(node);
    const std::uint32_t end = ts_node_end_byte(node);
    return text.substr(start, std::min<std::size_t>(end - start, kMaxPredicateText));
}

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; });
    return out;
}

}  // namespace

// ------------------------------------------------------------------ Language

Language::Language(const LanguageSpec& spec) : spec_(&spec), grammar_(spec.grammar()) {
    // Файлы запросов — один источник: номера шаблонов идут по порядку, позже — главнее.
    std::string source;
    for (const std::string_view q : spec.highlight_queries) {
        source += q;
        source += '\n';
    }
    std::uint32_t error_offset = 0;
    TSQueryError error_type = TSQueryErrorNone;
    query_ = ts_query_new(grammar_, source.data(), static_cast<std::uint32_t>(source.size()), &error_offset, &error_type);
    if (!query_) {
        // Строка ошибки — для сообщения (запрос встроенный: это баг сборки, ловит тест).
        const std::size_t line = static_cast<std::size_t>(std::ranges::count(source.substr(0, error_offset), '\n')) + 1;
        error_ = std::format("{}: highlights query error {} at line {}", spec.id, static_cast<int>(error_type), line);
        B3ED_ERROR("{}", error_);
        return;
    }
    const std::uint32_t captures = ts_query_capture_count(query_);
    capture_styles_.resize(captures);
    for (std::uint32_t i = 0; i < captures; ++i) {
        std::uint32_t len = 0;
        const char* name = ts_query_capture_name_for_id(query_, i, &len);
        capture_styles_[i] = style_for_capture(std::string_view(name, len));
    }
    parse_predicates();
}

Language::~Language() {
    if (query_) ts_query_delete(query_);
}

void Language::parse_predicates() {
    const std::uint32_t patterns = ts_query_pattern_count(query_);
    predicates_.resize(patterns);
    for (std::uint32_t p = 0; p < patterns; ++p) {
        std::uint32_t count = 0;
        const TSQueryPredicateStep* steps = ts_query_predicates_for_pattern(query_, p, &count);
        // Предикаты — последовательности шагов, каждая кончается Done.
        for (std::uint32_t i = 0; i < count;) {
            std::uint32_t j = i;
            while (j < count && steps[j].type != TSQueryPredicateStepTypeDone) ++j;
            const auto string_at = [&](std::uint32_t k) {
                std::uint32_t len = 0;
                const char* s = ts_query_string_value_for_id(query_, steps[k].value_id, &len);
                return std::string(s, len);
            };
            if (j > i && steps[i].type == TSQueryPredicateStepTypeString && j - i >= 2 &&
                steps[i + 1].type == TSQueryPredicateStepTypeCapture) {
                std::string op = string_at(i);
                Predicate pr;
                pr.negate = op.starts_with("not-");
                if (pr.negate) op.erase(0, 4);
                pr.capture = steps[i + 1].value_id;
                bool known = true;
                if (op == "eq?") {
                    pr.op = Predicate::Op::kEq;
                    if (j - i == 3 && steps[i + 2].type == TSQueryPredicateStepTypeCapture) {
                        pr.other_capture = steps[i + 2].value_id;
                    } else if (j - i == 3) {
                        pr.values.push_back(string_at(i + 2));
                    } else {
                        known = false;
                    }
                } else if (op == "match?" && j - i == 3 && steps[i + 2].type == TSQueryPredicateStepTypeString) {
                    pr.op = Predicate::Op::kMatch;
                    auto rx = Regex::compile(string_at(i + 2));
                    if (rx) {
                        pr.regex = std::make_shared<Regex>(std::move(*rx));
                    } else {
                        B3ED_WARN("{}: bad #match? regex: {}", spec_->id, rx.error().message);
                        known = false;
                    }
                } else if (op == "any-of?") {
                    pr.op = Predicate::Op::kAnyOf;
                    for (std::uint32_t k = i + 2; k < j; ++k)
                        if (steps[k].type == TSQueryPredicateStepTypeString) pr.values.push_back(string_at(k));
                } else {
                    known = false;  // #is?, #is-not?, #set! и т. п. — не ограничивают совпадение
                }
                if (known) predicates_[p].push_back(std::move(pr));
            }
            i = j + 1;
        }
    }
}

bool Language::predicates_hold(const TSQueryMatch& match, const TextSnapshot& text) const {
    if (match.pattern_index >= predicates_.size()) return true;
    const auto node_of = [&](std::uint32_t capture) -> std::optional<TSNode> {
        for (std::uint16_t i = 0; i < match.capture_count; ++i)
            if (match.captures[i].index == capture) return match.captures[i].node;
        return std::nullopt;
    };
    for (const Predicate& p : predicates_[match.pattern_index]) {
        const auto node = node_of(p.capture);
        if (!node) continue;
        const std::string value = node_text(text, *node);
        bool ok = true;
        switch (p.op) {
            case Predicate::Op::kEq:
                if (p.other_capture) {
                    const auto other = node_of(*p.other_capture);
                    ok = other && node_text(text, *other) == value;
                } else {
                    ok = !p.values.empty() && p.values.front() == value;
                }
                break;
            case Predicate::Op::kMatch: ok = p.regex && p.regex->search(value); break;
            case Predicate::Op::kAnyOf: ok = std::ranges::find(p.values, value) != p.values.end(); break;
        }
        if (ok == p.negate) return false;
    }
    return true;
}

// ----------------------------------------------------------------- Languages

Languages::Languages() {
    using namespace b3ed::embedded;
    specs_ = {
        {"c", "C", "source.c", {"c", "h"}, {}, {}, tree_sitter_c, {query_c_highlights}},
        // C++ дополняет запросы C (как в tree-sitter.json грамматики): сначала C, потом свои.
        {"cpp", "C++", "source.c++", {"cc", "cpp", "cxx", "c++", "hh", "hpp", "hxx", "h++", "ipp", "tpp", "inl"}, {}, {},
         tree_sitter_cpp, {query_c_highlights, query_cpp_highlights}},
        {"python", "Python", "source.python", {"py", "pyw", "pyi"}, {"SConstruct", "SConscript"}, {"python", "python3", "python2"},
         tree_sitter_python, {query_python_highlights}},
        {"javascript", "JavaScript", "source.js", {"js", "mjs", "cjs", "jsx"}, {}, {"node", "nodejs"}, tree_sitter_javascript,
         {query_javascript_highlights, query_javascript_jsx, query_javascript_params}},
        // Базовые захваты JS идут первыми, уточнения типов и параметров TS — последними.
        {"typescript", "TypeScript", "source.ts", {"ts", "mts", "cts"}, {}, {}, tree_sitter_typescript,
         {query_javascript_highlights, query_typescript_highlights},},
        {"tsx", "TypeScript (TSX)", "source.tsx", {"tsx"}, {}, {}, tree_sitter_tsx,
         {query_javascript_highlights, query_javascript_jsx, query_typescript_highlights},},
        {"json", "JSON", "source.json", {"json", "jsonc", "json5", "geojson"}, {".clang-format-ignore"}, {}, tree_sitter_json,
         {query_json_highlights}},
        {"rust", "Rust", "source.rust", {"rs"}, {}, {}, tree_sitter_rust, {query_rust_highlights}},
        {"bash", "Shell (Bash)", "source.shell.bash", {"sh", "bash", "zsh", "ksh", "ebuild", "eclass"},
         {".bashrc", ".bash_profile", ".bash_aliases", ".bash_logout", ".profile", ".zshrc", ".zprofile", "PKGBUILD", "APKBUILD"},
         {"bash", "sh", "zsh", "ksh", "dash"}, tree_sitter_bash, {query_bash_highlights}},
        {"go", "Go", "source.go", {"go"}, {}, {}, tree_sitter_go, {query_go_highlights}},
    };
}

Languages& Languages::builtin() {
    static Languages instance;
    return instance;
}

const Language* Languages::get(std::string_view id) {
    const std::scoped_lock lock(mutex_);
    for (const auto& [cid, lang] : compiled_)
        if (cid == id) return lang.get();
    const auto spec = std::ranges::find(specs_, id, &LanguageSpec::id);
    if (spec == specs_.end()) return nullptr;
    compiled_.emplace_back(spec->id, std::make_unique<Language>(*spec));
    return compiled_.back().second.get();
}

std::optional<std::string_view> Languages::detect(const std::filesystem::path& path, std::string_view first_line,
                                                  const std::vector<std::pair<std::string, std::string>>& associations) const {
    const std::string name = fs::to_utf8(path.filename());
    for (const auto& [pattern, id] : associations) {
        if (!glob_match(pattern, name)) continue;
        const auto spec = std::ranges::find(specs_, id, &LanguageSpec::id);
        if (spec != specs_.end()) return spec->id;
        if (id == "plain") return std::nullopt;  // явное «без подсветки»
    }
    for (const LanguageSpec& s : specs_)
        if (std::ranges::find(s.filenames, name) != s.filenames.end()) return s.id;
    std::string ext = fs::to_utf8(path.extension());
    if (!ext.empty()) {
        ext = lower(ext.substr(1));
        for (const LanguageSpec& s : specs_)
            if (std::ranges::find(s.extensions, ext) != s.extensions.end()) return s.id;
    }
    // "#!/usr/bin/env python3", "#!/bin/bash -e"
    if (first_line.starts_with("#!")) {
        std::string_view rest = first_line.substr(2);
        const auto token = [&]() {
            while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
            const std::size_t end = std::min(rest.find(' '), rest.size());
            const std::string_view t = rest.substr(0, end);
            rest.remove_prefix(end);
            return t;
        };
        std::string_view program = token();
        program = program.substr(program.rfind('/') == std::string_view::npos ? 0 : program.rfind('/') + 1);
        if (program == "env") {
            program = token();
            while (program.starts_with('-')) program = token();  // env -S python3
        }
        for (const LanguageSpec& s : specs_)
            if (std::ranges::find(s.interpreters, program) != s.interpreters.end()) return s.id;
    }
    return std::nullopt;
}

}  // namespace b3ed::syntax
