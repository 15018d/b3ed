// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Контекст отступов C/C++, Java и Python: ограниченный лексический проход с контрольными
// точками. Не зависит от tree-sitter, потоков и подсветки. При недоступном контексте
// вызывающий сохраняет обычный отступ, без предположений о незавершённом разборе.

#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/indent.hpp"
#include "core/text_change.hpp"

namespace b3ed {
namespace text_detail {
class TextReader;
}

struct SyntaxNewline {
    std::string indent;
    std::optional<std::string> closing_indent;
    std::size_t trim_end = 0;  // пробелы справа от каретки перед закрывающей скобкой
};

class SyntaxIndent {
public:
    static constexpr std::size_t kScanBudget = 65536;
    static constexpr std::size_t kMaxCheckpoints = 256;
    static constexpr std::size_t kMaxDepth = 256;

    void begin_input() noexcept { remaining_ = kScanBudget; }
    void invalidate(std::span<const TextChange> changes);
    void reset(IndentSyntax syntax);
    void warm(const TextSnapshot& text, std::size_t pos);
    std::optional<SyntaxNewline> newline(const TextSnapshot& text, std::size_t pos,
                                         IndentStyle style, bool expand_pairs);
    std::optional<std::string> closing_indent(const TextSnapshot& text, std::size_t pos,
                                              char closer);

private:
    enum class Lex { Code, LineComment, BlockComment, String, TripleString, RawString, Directive };
    enum class Statement { Empty, Other, Async, Suite, Exit };
    enum class Token { Other, Open, Close, Colon, Backslash };
    struct Delimiter {
        char opening;
        std::size_t offset;
    };
    struct State {
        Lex lex = Lex::Code;
        Statement statement = Statement::Empty;
        Token last = Token::Other;
        char quote = 0;
        bool escaped = false;
        bool line_code = false;
        bool overflow = false;
        std::size_t line_start = 0;
        std::size_t statement_start = 0;
        std::size_t last_offset = 0;
        std::string raw_end;
        std::vector<Delimiter> stack;
    };
    struct Checkpoint {
        std::size_t offset = 0;
        State state;
    };

    std::optional<State> context(const TextSnapshot& text, std::size_t pos);
    void checkpoint(std::size_t offset, const State& state);
    void word(State& state, std::string_view token, std::size_t offset) const;
    void newline_state(State& state, std::size_t offset) const;
    static void punctuation(State& state, char c, std::size_t offset);
    static std::string indentation(const TextSnapshot& text, std::size_t offset);
    std::size_t scan_word(State& state, const TextSnapshot& text, text_detail::TextReader& reader,
                          std::size_t pos, std::size_t end) const;
    std::size_t scan_code(State& state, const TextSnapshot& text, text_detail::TextReader& reader,
                          std::size_t pos, std::size_t end) const;
    std::size_t scan_token(State& state, const TextSnapshot& text, text_detail::TextReader& reader,
                           std::size_t pos, std::size_t end) const;

    IndentSyntax syntax_ = IndentSyntax::None;
    std::size_t remaining_ = kScanBudget;
    std::vector<Checkpoint> checkpoints_;
};

}  // namespace b3ed
