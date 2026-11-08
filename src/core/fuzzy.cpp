// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/fuzzy.hpp"

#include "core/case_fold.hpp"
#include "core/utf8.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace b3ed {

std::size_t edit_distance(std::string_view a, std::string_view b) {
    std::vector<std::size_t> prev(b.size() + 1);
    std::vector<std::size_t> cur(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) prev[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t subst = prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, subst});
        }
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

namespace {

struct Char {
    char32_t folded;
    char32_t original;
    std::size_t byte;
};

std::vector<Char> decode(std::string_view s) {
    std::vector<Char> out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const utf8::Decoded d = utf8::decode(s, i);
        out.push_back({simple_fold(d.cp), d.cp, i});
        i += d.len;
    }
    return out;
}

bool is_separator(char32_t c) noexcept {
    return c == U' ' || c == U'_' || c == U'.' || c == U'/' || c == U'\\' || c == U'-' || c == U':';
}

bool is_upper_ascii(char32_t c) noexcept { return c >= U'A' && c <= U'Z'; }

// Веса — подобраны так, чтобы начало слова и подряд идущие символы перевешивали пропуски.
constexpr int kMatch = 16;
constexpr int kFirstCharBonus = 24;   // совпадение с самым первым символом кандидата
constexpr int kBoundaryBonus = 20;    // начало слова
constexpr int kCamelBonus = 16;       // переход в CamelCase
constexpr int kConsecutiveBonus = 18; // подряд: точное слово должно обгонять акроним из начал слов
constexpr int kGapPenalty = 1;        // за каждый пропущенный символ
constexpr int kLeadingGapPenalty = 1; // за символы до первого совпадения

int position_bonus(const std::vector<Char>& c, std::size_t j) {
    if (j == 0) return kFirstCharBonus;
    if (is_separator(c[j - 1].original)) return kBoundaryBonus;
    if (is_upper_ascii(c[j].original) && !is_upper_ascii(c[j - 1].original)) return kCamelBonus;
    return 0;
}

}  // namespace

bool fuzzy_may_match(std::string_view query, std::string_view candidate) noexcept {
    const auto lower = [](unsigned char ch) { return (ch >= 'A' && ch <= 'Z') ? static_cast<unsigned char>(ch - 'A' + 'a') : ch; };
    std::size_t k = 0;
    for (const char qc : query)
        if ((static_cast<unsigned char>(qc) & 0x80U) != 0) return true;  // не-ASCII: свёртка регистра сложнее
    for (std::size_t j = 0; j < candidate.size() && k < query.size(); ++j)
        if (lower(static_cast<unsigned char>(candidate[j])) == lower(static_cast<unsigned char>(query[k]))) ++k;
    return k == query.size();
}

std::optional<FuzzyMatch> fuzzy_match(std::string_view query, std::string_view candidate) {
    const std::vector<Char> q = decode(query);
    const std::vector<Char> c = decode(candidate);
    if (q.empty()) return FuzzyMatch{};
    if (q.size() > c.size()) return std::nullopt;

    // Быстрая проверка: подпоследовательность вообще есть?
    std::size_t k = 0;
    for (std::size_t j = 0; j < c.size() && k < q.size(); ++j)
        if (c[j].folded == q[k].folded) ++k;
    if (k < q.size()) return std::nullopt;

    // Динамика: best[i][j] — лучшая оценка, если q[i] сопоставлен с c[j].
    // Переход из любого k < j: подряд (k == j - 1) — бонус, иначе штраф за пропуск
    // j - k - 1 символов. Линейный штраф позволяет держать максимум «на ходу»: O(|q|·|c|).
    constexpr int kNone = -1'000'000'000;
    const std::size_t n = c.size();
    std::vector<int> best(q.size() * n, kNone);
    std::vector<int> from(q.size() * n, -1);
    for (std::size_t i = 0; i < q.size(); ++i) {
        int run_best = kNone;  // max over k < j-1 of best[i-1][k] + k*gap (без учёта j)
        int run_arg = -1;
        for (std::size_t j = i; j < n; ++j) {
            if (i > 0 && j >= 2) {
                const std::size_t kk = j - 2;
                const int cand = best[((i - 1) * n) + kk];
                if (cand > kNone) {
                    const int v = cand + (static_cast<int>(kk) * kGapPenalty);
                    if (v > run_best) {
                        run_best = v;
                        run_arg = static_cast<int>(kk);
                    }
                }
            }
            if (c[j].folded != q[i].folded) continue;
            const int here = kMatch + position_bonus(c, j);
            int score = kNone;
            int arg = -1;
            if (i == 0) {
                score = here - (static_cast<int>(j) * kLeadingGapPenalty);
            } else {
                if (j >= 1 && best[((i - 1) * n) + j - 1] > kNone) {  // подряд
                    score = best[((i - 1) * n) + j - 1] + here + kConsecutiveBonus;
                    arg = static_cast<int>(j - 1);
                }
                if (run_best > kNone) {  // с пропуском
                    const int v = run_best - (static_cast<int>(j - 1) * kGapPenalty) + here;
                    if (v > score) {
                        score = v;
                        arg = run_arg;
                    }
                }
            }
            best[(i * n) + j] = score;
            from[(i * n) + j] = arg;
        }
    }

    // Лучшее окончание и восстановление позиций.
    int top = kNone;
    std::size_t end = 0;
    for (std::size_t j = 0; j < n; ++j) {
        const int v = best[((q.size() - 1) * n) + j];
        if (v > top) {
            top = v;
            end = j;
        }
    }
    if (top == kNone) return std::nullopt;
    FuzzyMatch m;
    m.score = top;
    m.positions.resize(q.size());
    std::size_t j = end;
    for (std::size_t i = q.size(); i-- > 0;) {
        m.positions[i] = c[j].byte;
        if (i > 0) j = static_cast<std::size_t>(from[(i * n) + j]);
    }
    return m;
}

}  // namespace b3ed
