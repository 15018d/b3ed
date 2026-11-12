// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/grapheme.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include "core/text_reader.hpp"
#include "core/utf8.hpp"

namespace b3ed::grapheme {
namespace {
enum class Break : std::uint8_t { Other, CR, LF, Control, Extend, ZWJ, Regional, Prepend, Spacing, L, V, T, LV, LVT };
enum class Indic : std::uint8_t { None, Linker, Extend, Consonant };
struct Properties {
    Break kind;
    Indic indic;
    bool pictographic;
};
struct PropertyRange { char32_t first; char32_t last; std::uint8_t bits; };
#include "core/grapheme_data.inc"

Properties properties(char32_t cp, bool invalid = false) noexcept {
    if (invalid) return {Break::Control, Indic::None, false};
    if (cp < 128) {
        if (cp == U'\r') return {Break::CR, Indic::None, false};
        if (cp == U'\n') return {Break::LF, Indic::None, false};
        return {cp < 32 || cp == 127 ? Break::Control : Break::Other, Indic::None, false};
    }
    if (cp >= 0xAC00 && cp <= 0xD7A3)
        return {(cp - 0xAC00) % 28 == 0 ? Break::LV : Break::LVT, Indic::None, false};
    const auto* const found = std::ranges::upper_bound(kProperties, cp, {}, &PropertyRange::first);
    if (found == kProperties.begin() || cp > std::prev(found)->last) return {Break::Other, Indic::None, false};
    const auto bits = static_cast<unsigned>(std::prev(found)->bits);
    return {static_cast<Break>(bits & 15U), static_cast<Indic>((bits >> 4U) & 3U), (bits & 64U) != 0};
}
bool control(Break kind) noexcept { return kind == Break::Control || kind == Break::CR || kind == Break::LF; }
// GB3..GB9b: правила, которым достаточно соседних кодовых точек.
std::optional<bool> local_boundary(Break left, Break right) noexcept {
    if (left == Break::CR && right == Break::LF) return false;
    if (control(left) || control(right)) return true;
    if (left == Break::L && (right == Break::L || right == Break::V || right == Break::LV || right == Break::LVT)) return false;
    if ((left == Break::LV || left == Break::V) && (right == Break::V || right == Break::T)) return false;
    if ((left == Break::LVT || left == Break::T) && right == Break::T) return false;
    if (right == Break::Extend || right == Break::ZWJ || right == Break::Spacing || left == Break::Prepend) return false;
    return std::nullopt;
}
class StringReader {
public:
    explicit StringReader(std::string_view text) : text_(text) {}
    std::size_t size() const noexcept { return text_.size(); }
    unsigned char byte(std::size_t pos) const { return static_cast<unsigned char>(text_[pos]); }
    CodePointAt code_point(std::size_t pos) const {
        if (pos >= size()) return {};
        const auto decoded = utf8::decode(text_, pos); return {decoded.cp, decoded.len};
    }
    std::size_t next(std::size_t pos) const { return pos >= size() ? size() : pos + code_point(pos).len; }
    std::size_t prev(std::size_t pos) const {
        if (pos == 0) return 0;
        auto p = pos - 1;
        for (int i = 0; i < 3 && p > 0 && utf8::is_continuation(byte(p)); ++i) --p;
        return p + code_point(p).len == pos ? p : pos - 1;
    }
private:
    std::string_view text_;
};
template<class Reader> std::size_t code_point_start(Reader& reader, std::size_t pos) {
    if (pos >= reader.size()) return reader.size();
    if (!utf8::is_continuation(reader.byte(pos))) return pos;
    auto start = pos;
    for (int i = 0; i < 3 && start > 0 && utf8::is_continuation(reader.byte(start)); ++i) --start;
    return start + reader.code_point(start).len > pos ? start : pos;
}
template<class Reader> Properties at(Reader& reader, std::size_t pos) {
    const auto cp = reader.code_point(pos);
    return properties(cp.cp, cp.cp == utf8::kReplacement && cp.len == 1);
}
template<class Reader> bool boundary(Reader& reader, std::size_t pos) {
    if (pos == 0 || pos == reader.size()) return true;
    if (pos > reader.size()) return false;
    const auto a = reader.byte(pos - 1);
    const auto b = reader.byte(pos);
    if (a < 128 && b < 128) return a != '\r' || b != '\n';
    if (code_point_start(reader, pos) != pos) return false;
    const auto left_pos = reader.prev(pos);
    const auto left = at(reader, left_pos);
    const auto right = at(reader, pos);
    if (const auto local = local_boundary(left.kind, right.kind)) return *local;
    // GB9c Unicode 18: Linker Extend* перед Consonant; предшествующая Consonant не требуется.
    if (right.indic == Indic::Consonant) {
        auto p = left_pos;
        for (;;) {
            const auto item = at(reader, p);
            if (item.indic == Indic::Linker) return false;
            if (item.indic != Indic::Extend || p == 0) break;
            p = reader.prev(p);
        }
    }
    if (left.kind == Break::ZWJ && right.pictographic && left_pos > 0) {
        auto p = reader.prev(left_pos);
        for (;;) {
            const auto item = at(reader, p);
            if (item.pictographic) return false;
            if (item.kind != Break::Extend || p == 0) break;
            p = reader.prev(p);
        }
    }
    if (left.kind == Break::Regional && right.kind == Break::Regional) {
        bool odd = true;
        auto p = left_pos;
        while (p > 0) {
            p = reader.prev(p);
            if (at(reader, p).kind != Break::Regional) break;
            odd = !odd;
        }
        return !odd;
    }
    return true;
}
template<class Reader> std::size_t next_boundary(Reader& reader, std::size_t pos) {
    if (pos >= reader.size()) return reader.size();
    auto p = reader.next(code_point_start(reader, pos));
    while (p < reader.size() && !boundary(reader, p)) p = reader.next(p);
    return p;
}
template<class Reader> std::size_t previous_boundary(Reader& reader, std::size_t pos) {
    pos = std::min(pos, reader.size());
    if (pos == 0) return 0;
    auto p = code_point_start(reader, pos);
    if (p == pos) p = reader.prev(p);
    while (p > 0 && !boundary(reader, p)) p = reader.prev(p);
    return p;
}
}  // namespace

bool State::boundary_before(char32_t cp, bool invalid) noexcept {
    const auto current = properties(cp, invalid);
    const auto previous = static_cast<Break>(previous_);
    bool result = true;
    if (started_) {
        const auto local = local_boundary(previous, current.kind);
        result = local.value_or(!((current.indic == Indic::Consonant && linker_extend_) ||
            (current.pictographic && previous == Break::ZWJ && pictographic_zwj_) ||
            (previous == Break::Regional && current.kind == Break::Regional && regional_odd_)));
    }
    pictographic_zwj_ = current.kind == Break::ZWJ && pictographic_extend_;
    pictographic_extend_ = current.pictographic || (current.kind == Break::Extend && pictographic_extend_);
    linker_extend_ = current.indic == Indic::Linker || (current.indic == Indic::Extend && linker_extend_);
    regional_odd_ = current.kind == Break::Regional && (previous != Break::Regional || !regional_odd_);
    previous_ = static_cast<std::uint8_t>(current.kind); started_ = true;
    return result;
}

TextRange backward_range(const TextSnapshot& text, std::size_t pos) {
    text_detail::TextReader reader(text); pos = std::min(pos, reader.size());
    const auto end = boundary(reader, pos) ? pos : next_boundary(reader, pos);
    return {previous_boundary(reader, pos), end};
}
TextRange forward_range(const TextSnapshot& text, std::size_t pos) {
    text_detail::TextReader reader(text); pos = std::min(pos, reader.size());
    const auto start = boundary(reader, pos) ? pos : previous_boundary(reader, pos);
    return {start, next_boundary(reader, pos)};
}
std::size_t next(const TextSnapshot& text, std::size_t pos) { text_detail::TextReader reader(text); return next_boundary(reader, pos); }
std::size_t previous(const TextSnapshot& text, std::size_t pos) { text_detail::TextReader reader(text); return previous_boundary(reader, pos); }
std::size_t next(std::string_view text, std::size_t pos) { StringReader reader(text); return next_boundary(reader, pos); }
std::size_t previous(std::string_view text, std::size_t pos) { StringReader reader(text); return previous_boundary(reader, pos); }
bool is_boundary(const TextSnapshot& text, std::size_t pos) { text_detail::TextReader reader(text); return boundary(reader, pos); }
bool is_boundary(std::string_view text, std::size_t pos) { StringReader reader(text); return boundary(reader, pos); }
std::size_t floor(const TextSnapshot& text, std::size_t pos) {
    text_detail::TextReader reader(text); pos = std::min(pos, reader.size()); return boundary(reader, pos) ? pos : previous_boundary(reader, pos);
}
std::size_t ceil(const TextSnapshot& text, std::size_t pos) {
    text_detail::TextReader reader(text); pos = std::min(pos, reader.size()); return boundary(reader, pos) ? pos : next_boundary(reader, pos);
}
std::size_t floor(std::string_view text, std::size_t pos) {
    StringReader reader(text); pos = std::min(pos, reader.size()); return boundary(reader, pos) ? pos : previous_boundary(reader, pos);
}
std::size_t ceil(std::string_view text, std::size_t pos) {
    StringReader reader(text); pos = std::min(pos, reader.size()); return boundary(reader, pos) ? pos : next_boundary(reader, pos);
}
}  // namespace b3ed::grapheme
