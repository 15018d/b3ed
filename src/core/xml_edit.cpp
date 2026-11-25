// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "core/xml_edit.hpp"

#include <algorithm>

#include "core/text_reader.hpp"

namespace b3ed {
namespace {
bool xml_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}
bool name_start(char32_t c) {
    // XML 1.0 Fifth Edition, NameStartChar (§2.3).
    return c == ':' || c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= 0xC0 && c <= 0xD6) || (c >= 0xD8 && c <= 0xF6) || (c >= 0xF8 && c <= 0x2FF) ||
           (c >= 0x370 && c <= 0x37D) || (c >= 0x37F && c <= 0x1FFF) ||
           (c >= 0x200C && c <= 0x200D) || (c >= 0x2070 && c <= 0x218F) ||
           (c >= 0x2C00 && c <= 0x2FEF) || (c >= 0x3001 && c <= 0xD7FF) ||
           (c >= 0xF900 && c <= 0xFDCF) || (c >= 0xFDF0 && c <= 0xFFFD) ||
           (c >= 0x10000 && c <= 0xEFFFF);
}
bool name_char(char32_t c) {
    return name_start(c) || c == '-' || c == '.' || (c >= '0' && c <= '9') || c == 0xB7 ||
           (c >= 0x300 && c <= 0x36F) || (c >= 0x203F && c <= 0x2040);
}
bool token_at(text_detail::TextReader& reader, std::size_t pos, std::size_t end,
              std::string_view token) {
    if (token.size() > end - pos) return false;
    for (std::size_t i = 0; i < token.size(); ++i)
        if (reader.byte(pos + i) != static_cast<unsigned char>(token[i])) return false;
    return true;
}
std::string indentation(const TextSnapshot& text, std::size_t pos) {
    const auto ws = leading_whitespace(text, text.line_of_offset(pos));
    return text.substr(ws.start, ws.length());
}
std::size_t columns(std::string_view indent, int width) {
    const auto step = static_cast<std::size_t>(std::max(1, width));
    std::size_t result = 0;
    for (const auto c : indent) result += c == '\t' ? step - (result % step) : 1;
    return result;
}
}  // namespace

void XmlEdit::reset() {
    checkpoints_.clear();
    begin_input();
}
void XmlEdit::invalidate(std::span<const TextChange> changes) {
    if (changes.empty()) return;
    const auto first = std::ranges::min(changes, {}, &TextChange::offset).offset;
    const auto after = std::ranges::upper_bound(checkpoints_, first, {}, &Checkpoint::offset);
    checkpoints_.erase(after, checkpoints_.end());
}
void XmlEdit::checkpoint(std::size_t offset, const State& state) {
    const auto at = std::ranges::lower_bound(checkpoints_, offset, {}, &Checkpoint::offset);
    if (at == checkpoints_.end() || at->offset != offset) checkpoints_.insert(at, {offset, state});
    if (checkpoints_.size() > kMaxCheckpoints) checkpoints_.erase(checkpoints_.begin() + 1);
}
bool XmlEdit::same_name(const TextSnapshot& text, TextRange a, TextRange b) {
    return a.length() == b.length() &&
           text.substr(a.start, a.length()) == text.substr(b.start, b.length());
}
void XmlEdit::finish_tag(const TextSnapshot& text, State& state, std::size_t end) {
    if (state.mode == Mode::StartName || state.mode == Mode::Attributes ||
        state.mode == Mode::AfterValue) {
        if (state.stack.size() == kMaxDepth)
            state.invalid = true;
        else
            state.stack.push_back(state.tag);
        state.last_open_end = end;
    } else if (state.mode == Mode::EndName || state.mode == Mode::EndClose) {
        if (state.stack.empty() || !same_name(text, state.tag.name, state.stack.back().name))
            state.invalid = true;
        else
            state.stack.pop_back();
    }
    state.mode = Mode::Text;
}

std::size_t XmlEdit::scan_special(text_detail::TextReader& reader, State& state, std::size_t pos,
                                  std::size_t end) {
    const auto c = reader.byte(pos);
    switch (state.mode) {
        case Mode::Comment:
            if (token_at(reader, pos, end, "-->")) {
                state.mode = state.markup_return;
                return pos + 3;
            }
            break;
        case Mode::CData:
            if (token_at(reader, pos, end, "]]>")) {
                state.mode = Mode::Text;
                return pos + 3;
            }
            break;
        case Mode::Pi:
            if (token_at(reader, pos, end, "?>")) {
                state.mode = state.markup_return;
                return pos + 2;
            }
            break;
        case Mode::Declaration:
            if (state.quote != 0) {
                if (c == static_cast<unsigned char>(state.quote)) state.quote = 0;
            } else if (c == '\'' || c == '"') {
                state.quote = static_cast<char>(c);
            } else if (token_at(reader, pos, end, "<!--")) {
                state.markup_return = Mode::Declaration;
                state.mode = Mode::Comment;
                return pos + 4;
            } else if (token_at(reader, pos, end, "<?")) {
                state.markup_return = Mode::Declaration;
                state.mode = Mode::Pi;
                return pos + 2;
            } else if (c == '[') {
                ++state.subset_depth;
            } else if (c == ']' && state.subset_depth != 0) {
                --state.subset_depth;
            } else if (c == '>' && state.subset_depth == 0) {
                state.mode = Mode::Text;
            }
            break;
        default:
            break;
    }
    return pos + 1;
}

std::size_t XmlEdit::scan_name(const TextSnapshot& text, text_detail::TextReader& reader,
                               State& state, std::size_t pos, std::size_t end) {
    const auto c = reader.byte(pos);
    const auto cp = reader.code_point(pos);
    if (name_char(cp.cp) && (state.tag.name.end != state.tag.name.start || name_start(cp.cp))) {
        if (cp.len > end - pos) return end;
        state.tag.name.end = pos + cp.len;
        if (state.tag.name.length() > kMaxNameBytes) state.invalid = true;
        return pos + cp.len;
    }
    if (state.tag.name.empty()) state.invalid = true;
    if (c == '>')
        finish_tag(text, state, pos + 1);
    else if (state.mode == Mode::StartName && c == '/')
        state.mode = Mode::SelfClose;
    else if (xml_space(c))
        state.mode = state.mode == Mode::StartName ? Mode::Attributes : Mode::EndClose;
    else
        state.invalid = true;
    return pos + 1;
}

std::size_t XmlEdit::scan(const TextSnapshot& text, text_detail::TextReader& reader, State& state,
                          std::size_t pos, std::size_t end) {
    const auto c = reader.byte(pos);
    // При нескольких курсорах предыдущая строка тоже может содержать ещё не
    // закрытый вводом тег. Новый '<' в начале строки даёт локальную точку восстановления.
    if (c == '<' && state.mode == Mode::Attributes &&
        text.line_of_offset(state.tag.offset) < text.line_of_offset(pos) &&
        leading_whitespace_to(text, pos).end == pos)
        state.mode = Mode::Text;
    switch (state.mode) {
        case Mode::Text:
            if (c == '<') {
                state.last_open_end = 0;
                state.tag = {.offset = pos, .name = {pos + 1, pos + 1}};
                state.mode = Mode::AfterLt;
            } else if (!xml_space(c)) {
                state.last_open_end = 0;
            }
            break;
        case Mode::AfterLt:
            if (c == '/') {
                state.tag.name = {pos + 1, pos + 1};
                state.mode = Mode::EndName;
            } else if (c == '?') {
                state.markup_return = Mode::Text;
                state.mode = Mode::Pi;
            } else if (token_at(reader, pos, end, "!--")) {
                state.markup_return = Mode::Text;
                state.mode = Mode::Comment;
                return pos + 3;
            } else if (token_at(reader, pos, end, "![CDATA[")) {
                state.mode = Mode::CData;
                return pos + 8;
            } else if (c == '!') {
                state.mode = Mode::Declaration;
                state.quote = 0;
                state.subset_depth = 0;
            } else if (name_start(reader.code_point(pos).cp)) {
                state.mode = Mode::StartName;
                return pos;
            } else {
                state.invalid = true;
            }
            break;
        case Mode::StartName:
        case Mode::EndName:
            return scan_name(text, reader, state, pos, end);
        case Mode::Attributes:
            if (xml_space(c)) break;
            if (c == '>') {
                finish_tag(text, state, pos + 1);
            } else if (c == '/') {
                state.mode = Mode::SelfClose;
            } else if (name_start(reader.code_point(pos).cp)) {
                state.mode = Mode::AttributeName;
                return pos;
            } else {
                state.invalid = true;
            }
            break;
        case Mode::AttributeName: {
            const auto cp = reader.code_point(pos);
            if (name_char(cp.cp)) return pos + std::min(cp.len, end - pos);
            state.mode = Mode::AfterAttributeName;
            return pos;
        }
        case Mode::AfterAttributeName:
            if (c == '=')
                state.mode = Mode::BeforeValue;
            else if (!xml_space(c))
                state.invalid = true;
            break;
        case Mode::BeforeValue:
            if (c == '\'' || c == '"') {
                state.quote = static_cast<char>(c);
                state.mode = Mode::Value;
            } else if (!xml_space(c)) {
                state.invalid = true;
            }
            break;
        case Mode::Value:
            if (c == static_cast<unsigned char>(state.quote))
                state.mode = Mode::AfterValue;
            else if (c == '<')
                state.invalid = true;
            break;
        case Mode::AfterValue:
            if (c == '>')
                finish_tag(text, state, pos + 1);
            else if (c == '/')
                state.mode = Mode::SelfClose;
            else if (xml_space(c))
                state.mode = Mode::Attributes;
            else
                state.invalid = true;
            break;
        case Mode::SelfClose:
        case Mode::EndClose:
            if (c == '>')
                finish_tag(text, state, pos + 1);
            else if (state.mode == Mode::SelfClose || !xml_space(c))
                state.invalid = true;
            break;
        case Mode::Comment:
        case Mode::CData:
        case Mode::Pi:
        case Mode::Declaration:
            return scan_special(reader, state, pos, end);
    }
    return pos + 1;
}

std::optional<XmlEdit::State> XmlEdit::context(const TextSnapshot& text, std::size_t pos) {
    if (pos > text.size()) return std::nullopt;
    if (checkpoints_.empty()) checkpoint(0, State{});
    const auto beyond = std::ranges::upper_bound(checkpoints_, pos, {}, &Checkpoint::offset);
    const auto saved = *std::prev(beyond);
    auto state = saved.state;
    auto p = saved.offset;
    const auto end = p + std::min(remaining_, pos - p);
    auto last_checkpoint = p;
    const auto target_line = line_start_at(text, pos);
    text_detail::TextReader reader(text);
    while (p < end && !state.invalid) {
        const auto next = scan(text, reader, state, p, end);
        if (next > p && ((reader.byte(next - 1) == '\n' && next == target_line) ||
                         (next - last_checkpoint >= 2048 && end - next >= 8))) {
            checkpoint(next, state);
            last_checkpoint = next;
        }
        p = next;
    }
    remaining_ -= p - saved.offset;
    if (p != pos || state.invalid) return std::nullopt;
    return state;
}
void XmlEdit::warm(const TextSnapshot& text, std::size_t pos) {
    (void)context(text, pos);
}
bool XmlEdit::can_comment(const TextSnapshot& text, std::size_t pos) {
    const auto state = context(text, pos);
    return state && state->mode == Mode::Text;
}

std::optional<bool> XmlEdit::has_closing_tag(const TextSnapshot& text, State state,
                                             std::size_t pos) {
    finish_tag(text, state, pos + 1);  // виртуальный ввод '>', ещё не вошедший в снимок
    if (state.invalid) return std::nullopt;
    const auto depth = state.stack.size();
    auto p = pos;
    const auto end = p + std::min(remaining_, text.size() - p);
    text_detail::TextReader reader(text);
    while (p < end && !state.invalid && state.stack.size() >= depth)
        p = scan(text, reader, state, p, end);
    remaining_ -= p - pos;
    if (state.stack.size() < depth) return true;
    if (state.invalid || p == text.size()) return false;
    return std::nullopt;
}
std::optional<XmlInsertion> XmlEdit::greater(const TextSnapshot& text, std::size_t pos,
                                             bool close_tags, bool align_closer) {
    const auto state = context(text, pos);
    if (!state || state->tag.name.empty()) return std::nullopt;
    if (close_tags && (state->mode == Mode::StartName || state->mode == Mode::Attributes ||
                       state->mode == Mode::AfterValue)) {
        if (pos < text.size() && text.at(pos) == '>') return std::nullopt;
        const auto closing = has_closing_tag(text, *state, pos);
        if (!closing || *closing) return std::nullopt;
        const auto name = text.substr(state->tag.name.start, state->tag.name.length());
        return XmlInsertion{pos, "></" + name + ">", 1};
    }
    if (align_closer && (state->mode == Mode::EndName || state->mode == Mode::EndClose) &&
        !state->stack.empty() && same_name(text, state->tag.name, state->stack.back().name)) {
        const auto ws = leading_whitespace_to(text, state->tag.offset);
        if (ws.end != state->tag.offset) return std::nullopt;
        const auto indent = indentation(text, state->stack.back().offset);
        const auto prefix = text.substr(state->tag.offset, pos - state->tag.offset);
        const auto replacement = indent + prefix + ">";
        return XmlInsertion{ws.start, replacement, replacement.size()};
    }
    return std::nullopt;
}
std::optional<SyntaxNewline> XmlEdit::newline(const TextSnapshot& text, std::size_t pos,
                                              IndentStyle style, bool expand_pairs) {
    const auto state = context(text, pos);
    if (!state) return std::nullopt;
    const auto ws = leading_whitespace_to(text, pos);
    SyntaxNewline result{text.substr(ws.start, ws.length()), std::nullopt, pos};
    if (state->mode == Mode::Text && state->last_open_end != 0 && !state->stack.empty() &&
        text.line_of_offset(state->last_open_end) == text.line_of_offset(pos)) {
        const auto& opening = state->stack.back();
        const auto base = indentation(text, opening.offset);
        result.indent = base + style.unit();
        auto right = pos;
        while (right < text.size() && right - pos < 1024 &&
               (text.at(right) == ' ' || text.at(right) == '\t'))
            ++right;
        const auto name = text.substr(opening.name.start, opening.name.length());
        const auto closer = "</" + name;
        text_detail::TextReader reader(text);
        if (token_at(reader, right, text.size(), closer)) {
            auto end = right + closer.size();
            while (end < text.size() && end - right < kMaxNameBytes + 1024 &&
                   xml_space(reader.byte(end)))
                ++end;
            if (end < text.size() && reader.byte(end) == '>') {
                result.indent = expand_pairs ? base + style.unit() : base;
                if (expand_pairs) {
                    result.closing_indent = base;
                    result.trim_end = right;
                }
            }
        }
    } else if (state->mode == Mode::Attributes || state->mode == Mode::AttributeName ||
               state->mode == Mode::AfterAttributeName || state->mode == Mode::BeforeValue ||
               state->mode == Mode::AfterValue) {
        const auto target = indentation(text, state->tag.offset) + style.unit();
        if (columns(result.indent, style.width) < columns(target, style.width))
            result.indent = target;
    }
    return result;
}
}  // namespace b3ed
