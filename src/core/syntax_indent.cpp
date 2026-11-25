// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/syntax_indent.hpp"

#include <algorithm>
#include <array>

#include "core/auto_pairs.hpp"
#include "core/text_reader.hpp"

namespace b3ed {
namespace {
bool word_byte(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c >= 128;
}
bool token_at(text_detail::TextReader& reader, std::size_t start, std::size_t end,
              std::string_view token) {
    if (token.size() > end - start) return false;
    for (std::size_t i = 0; i < token.size(); ++i)
        if (reader.byte(start + i) != static_cast<unsigned char>(token[i])) return false;
    return true;
}
bool space(char c) {
    return c == ' ' || c == '\t';
}
std::size_t columns(std::string_view text, int width) {
    const auto step = static_cast<std::size_t>(std::max(1, width));
    std::size_t result = 0;
    for (const char c : text) result += c == '\t' ? step - (result % step) : 1;
    return result;
}
std::string reduce_level(std::string_view indent, int width) {
    const auto step = static_cast<std::size_t>(std::max(1, width));
    const auto total = columns(indent, width);
    const auto target = total > step ? total - step : 0;
    std::size_t column = 0;
    std::string result;
    for (const char c : indent) {
        const auto next = column + (c == '\t' ? step - (column % step) : 1);
        if (next > target) {
            result.append(target - column, ' ');
            break;
        }
        result += c;
        column = next;
        if (column == target) break;
    }
    return result;
}
}  // namespace

void SyntaxIndent::reset(IndentSyntax syntax) {
    syntax_ = syntax;
    checkpoints_.clear();
    remaining_ = kScanBudget;
}

void SyntaxIndent::invalidate(std::span<const TextChange> changes) {
    if (changes.empty()) return;
    const auto first = std::ranges::min(changes, {}, &TextChange::offset).offset;
    const auto after = std::ranges::upper_bound(checkpoints_, first, {}, &Checkpoint::offset);
    checkpoints_.erase(after, checkpoints_.end());
}

void SyntaxIndent::checkpoint(std::size_t offset, const State& state) {
    const auto at = std::ranges::lower_bound(checkpoints_, offset, {}, &Checkpoint::offset);
    if (at == checkpoints_.end() || at->offset != offset) checkpoints_.insert(at, {offset, state});
    if (checkpoints_.size() > kMaxCheckpoints) checkpoints_.erase(checkpoints_.begin() + 1);
}

void SyntaxIndent::word(State& state, std::string_view token, std::size_t offset) const {
    if (state.statement == Statement::Empty) {
        state.statement_start = offset;
        state.statement = Statement::Other;
        if (syntax_ == IndentSyntax::Python) {
            constexpr std::array suites{
                "if",      "elif", "else", "for",   "while", "try",  "except",
                "finally", "with", "def",  "class", "match", "case",
            };
            constexpr std::array exits{"return", "raise", "break", "continue", "pass"};
            if (std::ranges::find(suites, token) != suites.end())
                state.statement = Statement::Suite;
            else if (std::ranges::find(exits, token) != exits.end())
                state.statement = Statement::Exit;
            else if (token == "async")
                state.statement = Statement::Async;
        }
    } else if (state.statement == Statement::Async) {
        state.statement = token == "def" || token == "for" || token == "with" ? Statement::Suite
                                                                              : Statement::Other;
    }
    state.line_code = true;
    state.last = Token::Other;
}

void SyntaxIndent::punctuation(State& state, char c, std::size_t offset) {
    if (state.statement == Statement::Empty) {
        state.statement = Statement::Other;
        state.statement_start = offset;
    }
    state.line_code = true;
    state.last = Token::Other;
    if (closing_bracket(c) != '\0') {
        if (state.stack.size() < kMaxDepth)
            state.stack.push_back({c, offset});
        else
            state.overflow = true;
        state.last = Token::Open;
    } else if (c == ')' || c == ']' || c == '}') {
        if (!state.stack.empty() && closing_bracket(state.stack.back().opening) == c)
            state.stack.pop_back();
        else
            state.stack
                .clear();  // ошибочный диапазон не даёт основания выравнивать следующие скобки
        state.last = Token::Close;
    } else if (c == ':') {
        state.last = Token::Colon;
    } else if (c == '\\') {
        state.last = Token::Backslash;
    }
    state.last_offset = offset;
}

void SyntaxIndent::newline_state(State& state, std::size_t offset) const {
    const bool continuation = syntax_ == IndentSyntax::Python &&
                              (!state.stack.empty() || state.last == Token::Backslash ||
                               state.lex == Lex::TripleString || state.lex == Lex::String);
    if (!continuation) state.statement = Statement::Empty;
    state.last = Token::Other;
    state.line_code = false;
    state.line_start = offset;
}

std::size_t SyntaxIndent::scan_word(State& state, const TextSnapshot& text,
                                    text_detail::TextReader& reader, std::size_t p,
                                    std::size_t end) const {
    const auto start = p;
    const auto c = static_cast<char>(reader.byte(p));
    const bool number = c >= '0' && c <= '9';
    while (p < end && (word_byte(reader.byte(p)) || (syntax_ == IndentSyntax::Cpp && number && reader.byte(p) == '\'' &&
                                                     p + 1 < end && word_byte(reader.byte(p + 1)))))
        ++p;
    std::array<char, 16> token_bytes{};
    const auto length = p - start;
    if (length <= token_bytes.size())
        for (std::size_t i = 0; i < length; ++i) token_bytes[i] = static_cast<char>(reader.byte(start + i));
    const std::string_view token(token_bytes.data(), length <= token_bytes.size() ? length : 0);
    word(state, token, start);
    const bool raw =
        syntax_ == IndentSyntax::Cpp &&
        (token == "R" || token == "u8R" || token == "uR" || token == "UR" || token == "LR");
    if (raw && p < end && reader.byte(p) == '"') {
        auto delimiter_end = p + 1;
        while (delimiter_end < end && delimiter_end - (p + 1) <= 16 &&
               reader.byte(delimiter_end) > 32 && reader.byte(delimiter_end) != '(' &&
               reader.byte(delimiter_end) != ')' && reader.byte(delimiter_end) != '\\')
            ++delimiter_end;
        if (delimiter_end < end && delimiter_end - (p + 1) <= 16 &&
            reader.byte(delimiter_end) == '(') {
            state.raw_end = ")" + text.substr(p + 1, delimiter_end - (p + 1)) + "\"";
            state.lex = Lex::RawString;
            p = delimiter_end + 1;
        }
    }
    return p;
}

std::size_t SyntaxIndent::scan_code(State& state, const TextSnapshot& text,
                                    text_detail::TextReader& reader, std::size_t p,
                                    std::size_t end) const {
    const auto c = static_cast<char>(reader.byte(p));
    if (c == '\n' || space(c)) {
        ++p;
    } else if ((syntax_ == IndentSyntax::Cpp || syntax_ == IndentSyntax::Java) && token_at(reader, p, end, "//")) {
        state.lex = Lex::LineComment;
        p += 2;
    } else if ((syntax_ == IndentSyntax::Cpp || syntax_ == IndentSyntax::Java) && token_at(reader, p, end, "/*")) {
        state.lex = Lex::BlockComment;
        p += 2;
    } else if (c == '#' && syntax_ == IndentSyntax::Python) {
        state.lex = Lex::LineComment;
        ++p;
    } else if (c == '#' && syntax_ == IndentSyntax::Cpp && !state.line_code) {
        state.lex = Lex::Directive;
        ++p;
    } else if (c == '\'' || c == '"') {
        punctuation(state, 'x', p);
        state.quote = c;
        state.escaped = false;
        const std::string triple(3, c);
        if ((syntax_ == IndentSyntax::Python || (syntax_ == IndentSyntax::Java && c == '"')) && token_at(reader, p, end, triple)) {
            state.lex = Lex::TripleString;
            p += 3;
        } else {
            state.lex = Lex::String;
            ++p;
        }
    } else if (word_byte(reader.byte(p))) {
        p = scan_word(state, text, reader, p, end);
    } else {
        punctuation(state, c, p);
        ++p;
    }
    return p;
}

std::size_t SyntaxIndent::scan_token(State& state, const TextSnapshot& text,
                                     text_detail::TextReader& reader, std::size_t p,
                                     std::size_t end) const {
    if (state.lex == Lex::Code) return scan_code(state, text, reader, p, end);
    const auto c = static_cast<char>(reader.byte(p));
    if (state.lex == Lex::LineComment || state.lex == Lex::Directive) {
        ++p;
        if (c == '\n') {
            if (syntax_ != IndentSyntax::Cpp || !state.escaped) state.lex = Lex::Code;
            state.escaped = false;
        } else {
            state.escaped = c == '\\';
        }
    } else if (state.lex == Lex::BlockComment) {
        if (token_at(reader, p, end, "*/")) {
            state.lex = Lex::Code;
            p += 2;
        } else {
            ++p;
        }
    } else if (state.lex == Lex::RawString) {
        if (token_at(reader, p, end, state.raw_end)) {
            p += state.raw_end.size();
            state.lex = Lex::Code;
        } else {
            ++p;
        }
    } else {
        const std::string triple(3, state.quote);
        if (state.escaped) {
            state.escaped = false;
            ++p;
        } else if (c == '\\') {
            state.escaped = true;
            ++p;
        } else if (state.lex == Lex::TripleString && token_at(reader, p, end, triple)) {
            state.lex = Lex::Code;
            p += 3;
        } else if (state.lex == Lex::String && (c == state.quote || c == '\n')) {
            state.lex = Lex::Code;
            ++p;
        } else {
            ++p;
        }
    }
    return p;
}

std::optional<SyntaxIndent::State> SyntaxIndent::context(const TextSnapshot& text,
                                                         std::size_t pos) {
    if (syntax_ == IndentSyntax::None || syntax_ == IndentSyntax::Markdown ||
        syntax_ == IndentSyntax::Xml || pos > text.size()) return std::nullopt;
    if (checkpoints_.empty()) checkpoint(0, State{});
    const auto beyond = std::ranges::upper_bound(checkpoints_, pos, {}, &Checkpoint::offset);
    const auto& saved = *std::prev(beyond);
    if (remaining_ == 0 && saved.offset != pos) return std::nullopt;
    auto state = saved.state;
    const auto begin = saved.offset;
    std::size_t p = begin;
    const auto end = p + std::min(remaining_, pos - p);
    const auto target_line = line_start_at(text, pos);
    std::size_t last_checkpoint = p;
    text_detail::TextReader reader(text);
    while (p < end) {
        const auto c = static_cast<char>(reader.byte(p));
        p = scan_token(state, text, reader, p, end);
        if (c == '\n') {
            newline_state(state, p);
            if (p - last_checkpoint >= 2048 || p == target_line) {
                checkpoint(p, state);
                last_checkpoint = p;
            }
        }
    }
    remaining_ -= p - begin;
    if (p != pos || state.overflow) return std::nullopt;
    return state;
}

void SyntaxIndent::warm(const TextSnapshot& text, std::size_t pos) {
    (void)context(text, pos);
}

std::string SyntaxIndent::indentation(const TextSnapshot& text, std::size_t offset) {
    const auto ws = leading_whitespace(text, text.line_of_offset(offset));
    return text.substr(ws.start, ws.length());
}

std::optional<SyntaxNewline> SyntaxIndent::newline(const TextSnapshot& text, std::size_t pos,
                                                   IndentStyle style, bool expand_pairs) {
    const auto state = context(text, pos);
    if (!state) return std::nullopt;
    const auto ws = leading_whitespace_to(text, pos);
    SyntaxNewline result{
        text.substr(ws.start, std::min(ws.end, pos) - ws.start),
        std::nullopt,
        pos,
    };
    if (state->lex != Lex::Code && state->lex != Lex::LineComment) return result;
    if (!state->line_code) return result;  // ручной отступ и остаток строки справа не пересчитываем
    if (!state->stack.empty()) {
        const auto& opening = state->stack.back();
        auto right = pos;
        while (right < text.size() && right - pos < 1024 && space(text.at(right))) ++right;
        const bool before_closer = state->lex == Lex::Code && right < text.size() &&
                                   text.at(right) == closing_bracket(opening.opening);
        const auto base = indentation(text, opening.offset);
        if (before_closer) {
            if (expand_pairs && state->last == Token::Open &&
                state->last_offset == opening.offset) {
                result.indent = base + style.unit();
                result.closing_indent = base;
                result.trim_end = right;
            } else {
                result.indent = base;
            }
        } else if ((opening.opening != '{' || syntax_ == IndentSyntax::Python ||
                    state->last == Token::Open) &&
                   state->line_code) {
            const auto target = base + style.unit();
            if (columns(target, style.width) > columns(result.indent, style.width) ||
                state->last == Token::Open)
                result.indent = target;
        }
    } else if (syntax_ == IndentSyntax::Python && state->line_code) {
        if (state->last == Token::Backslash ||
            (state->statement == Statement::Suite && state->last == Token::Colon)) {
            result.indent = indentation(text, state->statement_start) + style.unit();
        } else if (state->statement == Statement::Exit && state->last != Token::Backslash) {
            result.indent = reduce_level(indentation(text, state->statement_start), style.width);
        }
    }
    return result;
}

std::optional<std::string> SyntaxIndent::closing_indent(const TextSnapshot& text, std::size_t pos,
                                                        char closer) {
    const auto state = context(text, pos);
    if (!state || state->lex != Lex::Code || state->stack.empty() ||
        closing_bracket(state->stack.back().opening) != closer)
        return std::nullopt;
    if (leading_whitespace_to(text, pos).end != pos) return std::nullopt;
    return indentation(text, state->stack.back().offset);
}

}  // namespace b3ed
