// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Ограниченный XML-контекст для ввода тегов и отступов. Не зависит от подсветки;
// снимки контрольных точек хранят только позиции имён, а не копии текста.
#include "core/syntax_indent.hpp"

namespace b3ed {
struct XmlInsertion {
    std::size_t start;
    std::string text;
    std::size_t caret;  // относительно start
};
class XmlEdit {
public:
    static constexpr std::size_t kScanBudget = 65536;
    static constexpr std::size_t kMaxDepth = 256;
    static constexpr std::size_t kMaxNameBytes = 1024;
    static constexpr std::size_t kMaxCheckpoints = 256;

    void begin_input() noexcept { remaining_ = kScanBudget; }
    void reset();
    void invalidate(std::span<const TextChange> changes);
    void warm(const TextSnapshot& text, std::size_t pos);
    bool can_comment(const TextSnapshot& text, std::size_t pos);
    std::optional<XmlInsertion> greater(const TextSnapshot& text, std::size_t pos, bool close_tags,
                                        bool align_closer);
    std::optional<SyntaxNewline> newline(const TextSnapshot& text, std::size_t pos,
                                         IndentStyle style, bool expand_pairs);

private:
    enum class Mode {
        Text,
        AfterLt,
        StartName,
        EndName,
        Attributes,
        AttributeName,
        AfterAttributeName,
        BeforeValue,
        Value,
        AfterValue,
        SelfClose,
        EndClose,
        Comment,
        CData,
        Pi,
        Declaration,
    };
    struct Element {
        std::size_t offset = 0;
        TextRange name = {};
    };
    struct State {
        Mode mode = Mode::Text;
        Mode markup_return = Mode::Text;
        Element tag;
        std::vector<Element> stack;
        std::size_t last_open_end = 0;
        std::size_t subset_depth = 0;
        char quote = 0;
        bool invalid = false;
    };
    struct Checkpoint {
        std::size_t offset = 0;
        State state;
    };
    void checkpoint(std::size_t offset, const State& state);
    std::optional<State> context(const TextSnapshot& text, std::size_t pos);
    static bool same_name(const TextSnapshot& text, TextRange a, TextRange b);
    static void finish_tag(const TextSnapshot& text, State& state, std::size_t end);
    static std::size_t scan_name(const TextSnapshot& text, text_detail::TextReader& reader,
                                 State& state, std::size_t pos, std::size_t end);
    static std::size_t scan_special(text_detail::TextReader& reader, State& state, std::size_t pos,
                                    std::size_t end);
    static std::size_t scan(const TextSnapshot& text, text_detail::TextReader& reader, State& state,
                            std::size_t pos, std::size_t end);
    std::optional<bool> has_closing_tag(const TextSnapshot& text, State state, std::size_t pos);
    std::size_t remaining_ = kScanBudget;
    std::vector<Checkpoint> checkpoints_;
};
}  // namespace b3ed
