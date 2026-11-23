// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/search.hpp"

#include <algorithm>
#include <functional>
#include <string>

#include "core/case_fold.hpp"

namespace b3ed {
void for_each_match(const TextSnapshot& text, std::string_view needle, TextRange range,
                    const SearchOptions& options, bool overlapping,
                    const std::function<bool(TextRange)>& fn, const std::stop_token& stop) {
    range.end = std::min(range.end, text.size());
    if (needle.empty() || range.start >= range.end || needle.size() > range.length()) return;

    const std::string pattern = options.case_sensitive ? std::string(needle) : folded(needle);
    const std::boyer_moore_horspool_searcher searcher(pattern.begin(), pattern.end());
    const std::size_t n = pattern.size();

    std::string window;       // сырые байты: хвост предыдущих кусков + текущий кусок
    std::string folded_window;
    std::size_t window_start = range.start;  // абсолютная позиция window[0]
    std::size_t scan = 0;                     // откуда искать в окне (относительно)

    text.for_each_chunk(range.start, range.length(), [&](std::string_view chunk) {
        while (!chunk.empty()) {
            if (stop.stop_requested()) return false;
            constexpr std::size_t kBlock = std::size_t{64} * 1024;
            const auto part = chunk.substr(0, kBlock);
            chunk.remove_prefix(part.size());
            window.append(part);
            std::string_view hay = window;
            if (!options.case_sensitive) {
                folded_window = window;
                fold_case(folded_window);
                hay = folded_window;
            }

            while (scan + n <= hay.size()) {
                if (stop.stop_requested()) return false;
                const auto* const it = std::search(hay.begin() + static_cast<std::ptrdiff_t>(scan),
                                                   hay.end(), searcher);
                if (it == hay.end()) break;
                const auto rel = static_cast<std::size_t>(it - hay.begin());
                const TextRange m{window_start + rel, window_start + rel + n};
                if (!options.whole_word || is_whole_word(text, m)) {
                    if (!fn(m)) return false;
                    scan = overlapping ? rel + 1 : rel + n;
                } else {
                    scan = rel + 1;
                }
            }

            // Оставляем хвост, где может начаться совпадение, продолжающееся в следующем куске.
            const std::size_t keep_from =
                std::max(scan, hay.size() >= n ? hay.size() - (n - 1) : 0);
            const std::size_t drop = std::min(keep_from, window.size());
            window.erase(0, drop);
            window_start += drop;
            scan -= std::min(scan, drop);
        }
        return true;
    });
}

std::optional<TextRange> find_next(const TextSnapshot& text, std::string_view needle,
                                   std::size_t from, const SearchOptions& options) {
    std::optional<TextRange> found;
    for_each_match(text, needle, {from, text.size()}, options, false, [&](TextRange m) {
        found = m;
        return false;
    });
    return found;
}

std::optional<TextRange> find_prev(const TextSnapshot& text, std::string_view needle,
                                   std::size_t before, const SearchOptions& options) {
    before = std::min(before, text.size());
    if (needle.empty() || needle.size() > before) return std::nullopt;

    // Окна, растущие назад от before: стоимость пропорциональна расстоянию до совпадения.
    std::size_t window = std::max(std::size_t{64} * 1024, needle.size() * 4);
    std::size_t end = before;
    for (;;) {
        const std::size_t lo = end > window ? end - window : 0;
        std::optional<TextRange> last;
        // Перекрывающиеся: нужна именно последняя возможная позиция ("aa" в "aaa" → [1, 3)).
        for_each_match(text, needle, {lo, end}, options, true, [&](TextRange m) {
            last = m;
            return true;
        });
        if (last) return last;
        if (lo == 0) return std::nullopt;
        // Следующее окно левее; перекрытие в n − 1 байт ловит совпадения на стыке.
        end = std::min(before, lo + needle.size() - 1);
        window *= 2;
    }
}

std::vector<TextRange> find_all(const TextSnapshot& text, std::string_view needle,
                                const SearchOptions& options, std::size_t limit) {
    std::vector<TextRange> out;
    if (limit == 0) return out;
    for_each_match(text, needle, {0, text.size()}, options, false, [&](TextRange m) {
        out.push_back(m);
        return out.size() < limit;
    });
    return out;
}

}  // namespace b3ed
