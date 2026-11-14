// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <algorithm>
#include <cctype>
#include <functional>

#include "core/case_fold.hpp"
#include "core/regex.hpp"
#include "core/snippet.hpp"
#include "core/utf8.hpp"

namespace b3ed {
class SnippetTransform {
public:
    SnippetTransform(Regex compiled, std::string format, bool replace_all)
        : regex(std::move(compiled)), replacement(std::move(format)), global(replace_all) {}
    Regex regex;
    std::string replacement;
    bool global;
};
namespace {
char32_t upper(char32_t cp) {
    // Обратные пары простой свёртки, сохраняющие длину UTF-8.
    if (cp >= 'a' && cp <= 'z') return cp - 32;
    if ((cp >= 0xE0 && cp <= 0xF6) || (cp >= 0xF8 && cp <= 0xFE) || (cp >= 0x430 && cp <= 0x44F) ||
        (cp >= 0x3B1 && cp <= 0x3C1) || (cp >= 0x3C3 && cp <= 0x3CB))
        return cp - 32;
    if (cp >= 0x450 && cp <= 0x45F) return cp - 80;
    // Пары Latin Extended-A и расширенной кириллицы, как в simple_fold.
    if (((cp >= 0x0101 && cp <= 0x0130) || (cp >= 0x0133 && cp <= 0x0138) ||
         (cp >= 0x014B && cp <= 0x0178) || (cp >= 0x0461 && cp <= 0x0482) ||
         (cp >= 0x048B && cp <= 0x04C0) || (cp >= 0x04D1 && cp <= 0x0530)) &&
        (cp & 1U) != 0)
        return cp - 1;
    if (((cp >= 0x013A && cp <= 0x0148) || (cp >= 0x017A && cp <= 0x017E) ||
         (cp >= 0x04C2 && cp <= 0x04CE)) &&
        (cp & 1U) == 0)
        return cp - 1;
    if (cp == 0xFF) return 0x178;
    if (cp == 0x4CF) return 0x4C0;
    if (cp == 0x3AC) return 0x386;
    if (cp >= 0x3AD && cp <= 0x3AF) return cp - 0x25;
    if (cp == 0x3CC) return 0x38C;
    if (cp == 0x3CD || cp == 0x3CE) return cp - 0x3F;
    return cp;
}
std::string change_case(std::string_view value, std::string_view op) {
    std::string out;
    bool first = true;
    bool next_word = false;
    bool previous_lower = false;
    const bool words =
        op == "camelcase" || op == "pascalcase" || op == "snakecase" || op == "kebabcase";
    for (std::size_t i = 0; i < value.size();) {
        const auto decoded = utf8::decode(value, i);
        i += decoded.len;
        auto cp = decoded.cp;
        const bool separator = cp == '_' || cp == '-' || cp == ' ' || cp == '\t';
        if (words && separator) {
            next_word = !out.empty();
            previous_lower = false;
            continue;
        }
        const bool uppercase = upper(simple_fold(cp)) == cp && simple_fold(cp) != cp;
        if ((op == "snakecase" || op == "kebabcase") && !out.empty() &&
            (next_word || (previous_lower && uppercase)))
            out += op == "snakecase" ? '_' : '-';
        if (op == "upcase" || (op == "capitalize" && first) ||
            ((op == "camelcase" || op == "pascalcase") &&
             (next_word || (first && op == "pascalcase"))))
            cp = upper(cp);
        else if (op == "downcase" || op == "snakecase" || op == "kebabcase" ||
                 (op == "camelcase" && first))
            cp = simple_fold(cp);
        utf8::append(out, cp);
        previous_lower = !separator && !uppercase;
        first = false;
        next_word = false;
    }
    return out;
}
std::size_t number(std::string_view value, std::size_t& pos) {
    std::size_t n = 0;
    while (pos < value.size() && value[pos] >= '0' && value[pos] <= '9') {
        n = std::min<std::size_t>(10000, (n * 10) + static_cast<unsigned>(value[pos++] - '0'));
    }
    return n;
}
Result<std::string> format_match(const std::function<std::string(std::size_t)>& group,
                                 std::string_view format, int depth = 0, bool validate = false) {
    if (depth > 16) return Error{0, "Snippet transform format is too deeply nested"};
    std::string out;
    for (std::size_t p = 0; p < format.size();) {
        if (out.size() > kMaxSnippetBytes) return Error{0, "Snippet format output is too large"};
        const char c = format[p++];
        if (c == '\\' && p < format.size()) {
            out += format[p++];
            continue;
        }
        if (c != '$' || p == format.size()) {
            out += c;
            continue;
        }
        const bool braced = format[p] == '{';
        if (braced) ++p;
        const auto begin = p;
        const auto index = number(format, p);
        if (p == begin) return Error{0, "Invalid snippet capture reference"};
        const auto value = group(index);
        std::string replacement = value;
        if (braced && p < format.size() && format[p] == ':') {
            const auto action = ++p;
            std::size_t level = 0;
            while (p < format.size()) {
                if (format[p] == '\\' && p + 1 < format.size()) {
                    p += 2;
                    continue;
                }
                if (format[p] == '{') ++level;
                if (format[p] == '}') {
                    if (level == 0) break;
                    --level;
                }
                ++p;
            }
            auto const body = format.substr(action, p - action);
            if (body.starts_with('/')) {
                const auto op = body.substr(1);
                if (op != "upcase" && op != "downcase" && op != "capitalize" && op != "camelcase" &&
                    op != "pascalcase" && op != "snakecase" && op != "kebabcase")
                    return Error{0, "Unknown snippet case conversion"};
                replacement = change_case(value, op);
            } else {
                std::string_view selected;
                if (body.starts_with('+')) {
                    selected = value.empty() && !validate ? std::string_view{} : body.substr(1);
                } else if (body.starts_with('?')) {
                    std::size_t split = 1;
                    std::size_t nested = 0;
                    for (; split < body.size(); ++split) {
                        if (body[split] == '\\' && split + 1 < body.size()) {
                            ++split;
                            continue;
                        }
                        if (body[split] == '{')
                            ++nested;
                        else if (body[split] == '}')
                            --nested;
                        else if (body[split] == ':' && nested == 0)
                            break;
                    }
                    if (split == body.size()) return Error{0, "Missing snippet conditional branch"};
                    if (validate) {
                        const auto left =
                            format_match(group, body.substr(1, split - 1), depth + 1, true);
                        if (!left) return left.error();
                        const auto right =
                            format_match(group, body.substr(split + 1), depth + 1, true);
                        if (!right) return right.error();
                    }
                    if (!validate)
                        selected =
                            value.empty() ? body.substr(split + 1) : body.substr(1, split - 1);
                } else if (!value.empty() && !validate) {
                    replacement = value;
                    if (braced && (p >= format.size() || format[p] != '}'))
                        return Error{0, "Unclosed snippet capture"};
                    if (braced) ++p;
                    out += replacement;
                    continue;
                } else {
                    selected = body.substr(body.starts_with('-') ? 1 : 0);
                }
                const auto expanded = format_match(group, selected, depth + 1, validate);
                if (!expanded) return expanded.error();
                replacement = *expanded;
            }
        }
        if (braced && (p >= format.size() || format[p] != '}'))
            return Error{0, "Unclosed snippet capture"};

        if (braced) ++p;
        out += replacement;
        if (out.size() > kMaxSnippetBytes) return Error{0, "Snippet transform output is too large"};
    }
    return out;
}
}  // namespace

Result<std::shared_ptr<const SnippetTransform>> compile_snippet_transform(
    const std::string& pattern, std::string replacement, std::string_view options) {
    if (pattern.size() > 1024 || replacement.size() > 4096)
        return Error{0, "Snippet transform is too large"};
    if (std::ranges::any_of(options, [](char c) {
            return std::string_view("gimsu").find(c) == std::string_view::npos;
        }))
        return Error{0, "Unsupported snippet regex option"};
    const auto valid =
        format_match([](std::size_t) { return std::string{}; }, replacement, 0, true);
    if (!valid) return valid.error();
    auto regex =
        Regex::compile(pattern, {
                                    .case_sensitive = options.find('i') == std::string_view::npos,
                                    .dot_all = options.find('s') != std::string_view::npos,
                                    .multiline = options.find('m') != std::string_view::npos,
                                    .match_limit = 10000,
                                });
    if (!regex) return regex.error();
    if (regex->capture_count() > 64) return Error{0, "Too many snippet capture groups"};
    return std::shared_ptr<const SnippetTransform>(std::make_shared<SnippetTransform>(
        std::move(*regex), std::move(replacement), options.find('g') != std::string_view::npos));
}

Result<std::string> transform_snippet_value(const SnippetTransform& transform,
                                            std::string_view value) {
    if (value.size() > kMaxSnippetBytes) return Error{0, "Snippet transform input is too large"};
    const PieceTree text(value);
    std::string out;
    std::size_t copied = 0;
    std::size_t matches = 0;
    Status error;
    const auto status = for_each_regex_match(
        text, transform.regex, {0, value.size()}, [&](const RegexMatch& match) {
            const auto expanded = format_match(
                [&](std::size_t index) { return match.group_text(index); }, transform.replacement);
            if (!expanded) {
                error = expanded.error();
                return false;
            }
            out.append(value.substr(copied, match.range().start - copied));
            out += *expanded;
            copied = match.range().end;
            if (++matches > 1024 || out.size() > kMaxSnippetBytes) {
                error = Error{0, "Snippet transform limit exceeded"};
                return false;
            }
            return transform.global;
        });
    if (!status) return status.error();
    if (!error) return error.error();
    if (matches == 0) {
        bool has_else = false;
        for (std::size_t p = 0; p + 2 < transform.replacement.size(); ++p) {
            if (transform.replacement[p] != '$' || transform.replacement[p + 1] != '{') continue;
            auto n = p + 2;
            number(transform.replacement, n);
            if (n + 1 < transform.replacement.size() && transform.replacement[n] == ':' &&
                transform.replacement[n + 1] != '/' && transform.replacement[n + 1] != '+')
                has_else = true;
        }
        if (has_else)
            return format_match([](std::size_t) { return std::string{}; }, transform.replacement);
    }
    out.append(value.substr(copied));
    if (out.size() > kMaxSnippetBytes) return Error{0, "Snippet transform output is too large"};
    return out;
}
}  // namespace b3ed
