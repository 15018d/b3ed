// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/line_endings.hpp"

#include <cerrno>
#include <cstring>

namespace b3ed {

std::string_view to_string(LineEnding e) noexcept {
    switch (e) {
        case LineEnding::LF: return "LF";
        case LineEnding::CRLF: return "CRLF";
        case LineEnding::CR: return "CR";
    }
    return "?";
}

std::string_view line_ending_chars(LineEnding e) noexcept {
    switch (e) {
        case LineEnding::LF: return "\n";
        case LineEnding::CRLF: return "\r\n";
        case LineEnding::CR: return "\r";
    }
    return "\n";
}

LineEnding LineEndingStats::dominant(LineEnding fallback) const noexcept {
    if (total() == 0) return fallback;
    if (lf >= crlf && lf >= cr) return LineEnding::LF;
    if (crlf >= cr) return LineEnding::CRLF;
    return LineEnding::CR;
}

LineEndingStats count_line_endings(std::string_view text) noexcept {
    return count_line_endings(text, {}).value();
}
Result<LineEndingStats> count_line_endings(std::string_view text,
                                           const std::function<bool()>& cancelled) {
    std::size_t checkpoint = 0;
    LineEndingStats s;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (i >= checkpoint) {
            if (cancelled && cancelled()) return Error{ECANCELED, "Line ending scan cancelled"};
            checkpoint = i + 65536;
        }
        if (text[i] == '\n') {
            ++s.lf;
        } else if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') {
                ++s.crlf;
                ++i;
            } else {
                ++s.cr;
            }
        }
    }
    return s;
}

LineEndingStats normalize_to_lf(std::string& text) {
    return normalize_to_lf(text, {}).value();
}
Result<LineEndingStats> normalize_to_lf(std::string& text, const std::function<bool()>& cancelled) {
    const auto scanned = count_line_endings(text, cancelled);
    if (!scanned) return scanned.error();
    const LineEndingStats s = *scanned;
    if (s.crlf == 0 && s.cr == 0) return s;  // частый случай — ничего не трогаем

    // Сжатие на месте: результат никогда не длиннее исходника.
    std::size_t w = 0;
    std::size_t checkpoint = 0;
    for (std::size_t r = 0; r < text.size(); ++r) {
        if (r >= checkpoint) {
            if (cancelled && cancelled()) return Error{ECANCELED, "Normalization cancelled"};
            checkpoint = r + 65536;
        }
        if (text[r] == '\r') {
            text[w++] = '\n';
            if (r + 1 < text.size() && text[r + 1] == '\n') ++r;
        } else {
            text[w++] = text[r];
        }
    }
    text.resize(w);
    return s;
}

void append_converted(std::string& out, std::string_view lf_text, LineEnding style) {
    if (style == LineEnding::LF) {
        out.append(lf_text);
        return;
    }
    const std::string_view eol = line_ending_chars(style);
    std::size_t pos = 0;
    while (pos < lf_text.size()) {
        const auto* nl = static_cast<const char*>(
            std::memchr(lf_text.data() + pos, '\n', lf_text.size() - pos));
        if (!nl) {
            out.append(lf_text.substr(pos));
            break;
        }
        const auto idx = static_cast<std::size_t>(nl - lf_text.data());
        out.append(lf_text.substr(pos, idx - pos));
        out.append(eol);
        pos = idx + 1;
    }
}

}  // namespace b3ed
