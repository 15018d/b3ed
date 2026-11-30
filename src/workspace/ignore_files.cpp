// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/ignore_files.hpp"

#include <algorithm>
#include <bitset>
#include <cerrno>
#include <optional>
#include <ranges>
#include <vector>

#include "platform/fs.hpp"

namespace b3ed {
namespace {
constexpr std::size_t kMaxFileBytes = std::size_t{1024} * 1024;
constexpr std::size_t kMaxPatternBytes = std::size_t{256} * 1024;
constexpr std::size_t kMaxPatterns = 16384;
constexpr std::size_t kMaxPatternLength = 4096;
enum class Kind { kLiteral, kOne, kStar, kTree, kDirectories, kDirectoryBody, kClass };
struct Token {
    Kind kind;
    unsigned char byte = 0;
    std::bitset<256> characters = {};  // NOLINT(readability-redundant-member-init)
};
struct Pattern {
    bool negate = false;
    bool directory = false;
    bool basename = false;
    std::string literal;
    std::vector<Token> tokens;
};

std::optional<bool> character_class(std::string_view name, unsigned c) {
    const bool upper = c >= 'A' && c <= 'Z';
    const bool lower = c >= 'a' && c <= 'z';
    const bool digit = c >= '0' && c <= '9';
    if (name == "alnum") return upper || lower || digit;
    if (name == "alpha") return upper || lower;
    if (name == "blank") return c == ' ' || c == '\t';
    if (name == "cntrl") return c < 32 || c == 127;
    if (name == "digit") return digit;
    if (name == "graph") return c > 32 && c < 127;
    if (name == "lower") return lower;
    if (name == "print") return c >= 32 && c < 127;
    if (name == "punct") return c > 32 && c < 127 && !(upper || lower || digit);
    if (name == "space") return c == ' ' || (c >= '\t' && c <= '\r');
    if (name == "upper") return upper;
    if (name == "xdigit") return digit || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    return std::nullopt;
}

std::optional<Token> bracket(std::string_view pattern, std::size_t& position) {
    Token token{Kind::kClass};
    std::size_t next = position + 1;
    const bool negate = next < pattern.size() && (pattern[next] == '!' || pattern[next] == '^');
    if (negate) ++next;
    const auto first = next;
    while (next < pattern.size() && (pattern[next] != ']' || next == first)) {
        if (pattern.substr(next).starts_with("[:")) {
            const auto end = pattern.find(":]", next + 2);
            if (end == std::string_view::npos) return std::nullopt;
            const auto name = pattern.substr(next + 2, end - next - 2);
            for (unsigned c = 0; c < 256; ++c) {
                const auto matches = character_class(name, c);
                if (!matches) return std::nullopt;
                if (*matches) token.characters.set(c);
            }
            next = end + 2;
            continue;
        }
        if (pattern[next] == '\\') {
            ++next;
            if (next == pattern.size()) return std::nullopt;
        }
        const auto low = static_cast<unsigned char>(pattern[next++]);
        if (next + 1 < pattern.size() && pattern[next] == '-' && pattern[next + 1] != ']') {
            ++next;
            if (pattern[next] == '\\') {
                ++next;
                if (next == pattern.size()) return std::nullopt;
            }
            const auto high = static_cast<unsigned char>(pattern[next++]);
            for (unsigned c = low; c <= high; ++c) token.characters.set(c);
        } else {
            token.characters.set(low);
        }
    }
    if (next == pattern.size()) return std::nullopt;
    if (negate) token.characters.flip();
    position = next + 1;
    return token;
}

std::optional<Pattern> compile(std::string_view line) {
    while (!line.empty() && line.back() == ' ') {
        std::size_t escapes = 0;
        for (std::size_t i = line.size() - 1; i > 0 && line[i - 1] == '\\'; --i) ++escapes;
        if (escapes % 2 != 0) break;
        line.remove_suffix(1);
    }
    if (line.empty() || line.front() == '#') return std::nullopt;
    Pattern result;
    if (line.front() == '!') {
        result.negate = true;
        line.remove_prefix(1);
    }
    if (line.empty()) return std::nullopt;
    const bool anchored = line.front() == '/';
    if (anchored) line.remove_prefix(1);
    if (line.ends_with('/')) {
        result.directory = true;
        line.remove_suffix(1);
    }
    if (line.empty()) return std::nullopt;
    result.basename = !anchored && line.find('/') == std::string_view::npos;
    bool wildcard = false;
    for (std::size_t i = 0; i < line.size();) {
        const auto c = static_cast<unsigned char>(line[i++]);
        if (c == '\\') {
            if (i == line.size()) return std::nullopt;
            result.tokens.push_back({Kind::kLiteral, static_cast<unsigned char>(line[i++])});
        } else if (c == '*') {
            const auto start = i - 1;
            while (i < line.size() && line[i] == '*') ++i;
            const bool tree = i - start >= 2 && (start == 0 || line[start - 1] == '/') &&
                              (i == line.size() || line[i] == '/');
            if (tree && i < line.size()) {
                result.tokens.push_back({Kind::kDirectories});
                result.tokens.push_back({Kind::kDirectoryBody});
                ++i;
            } else {
                result.tokens.push_back({tree ? Kind::kTree : Kind::kStar});
            }
            wildcard = true;
        } else if (c == '?') {
            result.tokens.push_back({Kind::kOne});
            wildcard = true;
        } else if (c == '[') {
            --i;
            auto token = bracket(line, i);
            if (!token) return std::nullopt;
            result.tokens.push_back(*token);
            wildcard = true;
        } else {
            result.tokens.push_back({Kind::kLiteral, c});
        }
    }
    if (!wildcard) {
        for (const auto& token : result.tokens)
            result.literal.push_back(static_cast<char>(token.byte));
        result.tokens.clear();
    }
    return result;
}

// Автомат O(длина шаблона × длина пути), без рекурсии и экспоненциального отката.
bool matches(const Pattern& pattern, std::string_view text,
             const IgnoreFiles::Cancelled& cancelled) {
    if (pattern.tokens.empty()) return pattern.literal == text;
    const auto& tokens = pattern.tokens;
    std::vector<unsigned char> current(tokens.size() + 1);
    std::vector<unsigned char> next(current.size());
    current[0] = 1;
    const auto close = [&](auto& states) {
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            if (!states[i]) continue;
            if (tokens[i].kind == Kind::kStar || tokens[i].kind == Kind::kTree)
                states[i + 1] = 1;
            else if (tokens[i].kind == Kind::kDirectories)
                states[i + 2] = 1;
        }
    };
    close(current);
    for (std::size_t position = 0; position < text.size(); ++position) {
        if (position % 256 == 0 && cancelled && cancelled()) return false;
        const auto c = static_cast<unsigned char>(text[position]);
        std::ranges::fill(next, 0);
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            if (!current[i]) continue;
            const auto& token = tokens[i];
            switch (token.kind) {
                case Kind::kLiteral:
                    if (c == token.byte) next[i + 1] = 1;
                    break;
                case Kind::kOne:
                    if (c != '/') next[i + 1] = 1;
                    break;
                case Kind::kClass:
                    if (c != '/' && token.characters[c]) next[i + 1] = 1;
                    break;
                case Kind::kStar:
                    if (c != '/') next[i] = 1;
                    break;
                case Kind::kTree:
                    next[i] = 1;
                    break;
                case Kind::kDirectories:
                    next[c == '/' ? i : i + 1] = 1;
                    break;
                case Kind::kDirectoryBody:
                    next[c == '/' ? i - 1 : i] = 1;
                    break;
            }
        }
        close(next);
        current.swap(next);
    }
    return current.back() != 0;
}
}  // namespace

struct IgnoreFiles::Rules {
    std::filesystem::path directory;
    Scope parent;
    std::vector<Pattern> patterns;
    std::size_t bytes = 0;
};
IgnoreFiles::IgnoreFiles(Cancelled cancelled, Report report)
    : cancelled_(std::move(cancelled)), report_(std::move(report)) {}

Result<IgnoreFiles::Scope> IgnoreFiles::parse(const std::filesystem::path& directory,
                                              std::string_view text, Scope parent,
                                              const Cancelled& cancelled) {
    auto rules = std::make_shared<Rules>(Rules{directory, std::move(parent), {}, 0});
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    while (!text.empty()) {
        if (cancelled && cancelled()) return Error{ECANCELED, "Ignore parsing cancelled"};
        const auto end = std::min(text.find('\n'), text.size());
        auto line = text.substr(0, end);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (!line.empty() && line.front() != '#') {
            if (line.size() > kMaxPatternLength || rules->bytes + line.size() > kMaxPatternBytes ||
                rules->patterns.size() >= kMaxPatterns)
                return Error{0, "Ignore rules exceed the parsing budget"};
            if (auto pattern = compile(line)) {
                rules->bytes += line.size();
                rules->patterns.push_back(std::move(*pattern));
            }
        }
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    if (rules->patterns.empty()) return rules->parent;
    return Scope(std::move(rules));
}

IgnoreFiles::Scope IgnoreFiles::enter(const std::filesystem::path& directory, Scope parent) {
    if (cancelled_ && cancelled_()) return parent;
    const auto file = directory / ".gitignore";
    std::error_code error;
    const auto status = std::filesystem::symlink_status(file, error);
    if (error == std::errc::no_such_file_or_directory) return parent;
    const auto report = [&](std::string_view message) {
        if (report_) report_(file, message);
    };
    if (error) {
        report(error.message());
        return parent;
    }
    if (!std::filesystem::is_regular_file(status)) return parent;
    auto text = fs::read_file_bounded(file, kMaxFileBytes, cancelled_);
    if (cancelled_ && cancelled_()) return parent;
    if (!text) {
        report(text.error().message);
        return parent;
    }
    auto parsed = parse(directory, *text, parent, cancelled_);
    if (!parsed) {
        if (!(cancelled_ && cancelled_())) report(parsed.error().message);
        return parent;
    }
    if (*parsed == parent) return parent;
    const auto& rules = **parsed;
    if (pattern_bytes_ + rules.bytes > kMaxPatternBytes ||
        patterns_ + rules.patterns.size() > kMaxPatterns) {
        report("Ignore rules exceed the traversal budget");
        return parent;
    }
    pattern_bytes_ += rules.bytes;
    patterns_ += rules.patterns.size();
    return std::move(*parsed);
}

bool IgnoreFiles::excluded(const Scope& scope, const std::filesystem::path& path,
                           bool directory) const {
    const auto name = fs::to_utf8(path.filename());
    for (auto rules = scope; rules; rules = rules->parent) {
        const auto relative = path.lexically_relative(rules->directory);
        if (relative.empty() || *relative.begin() == "..") continue;
        const auto text = fs::to_generic_utf8(relative);
        for (const auto& pattern : std::views::reverse(rules->patterns)) {
            if (cancelled_ && cancelled_()) return false;
            if (pattern.directory && !directory) continue;
            if (matches(pattern, pattern.basename ? std::string_view(name) : std::string_view(text),
                        cancelled_))
                return !pattern.negate;
        }
    }
    return false;
}

bool IgnoreFiles::root(const std::filesystem::path& base, const std::filesystem::path& directory,
                       Scope& scope) {
    scope = enter(base);
    const auto relative = directory.lexically_relative(base);
    auto path = base;
    for (const auto& component : relative) {
        if (component == ".") continue;
        if (cancelled_ && cancelled_()) return false;
        path /= component;
        if (excluded(scope, path, true)) return true;
        scope = enter(path, std::move(scope));
    }
    return false;
}
}  // namespace b3ed
