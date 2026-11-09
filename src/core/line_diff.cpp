// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/line_diff.hpp"

#include <algorithm>
#include <functional>

namespace b3ed {
namespace {

std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    for (;;) {
        const std::size_t nl = text.find('\n', start);
        if (nl == std::string_view::npos) {
            lines.push_back(text.substr(start));
            return lines;
        }
        lines.push_back(text.substr(start, nl - start));
        start = nl + 1;
    }
}

// Сводка правок (удаления в a, вставки в b) в куски.
void emit(std::vector<LineChange>& out, std::size_t a0, std::size_t a1, std::size_t b0, std::size_t b1) {
    if (a0 == a1 && b0 == b1) return;
    LineChange c;
    c.line = b0;
    c.count = b1 - b0;
    c.base_line = a0;
    c.base_count = a1 - a0;
    if (a0 == a1) {
        c.kind = LineChange::Kind::kAdded;
    } else if (b0 == b1) {
        c.kind = LineChange::Kind::kDeleted;
    } else {
        c.kind = LineChange::Kind::kModified;
    }
    out.push_back(c);
}

}  // namespace

std::vector<LineChange> diff_lines(std::string_view base, std::string_view current, std::size_t max_edits) {
    std::vector<LineChange> out;
    if (base == current) return out;
    const std::vector<std::string_view> a = split_lines(base);
    const std::vector<std::string_view> b = split_lines(current);
    // Общие начало и конец — без Майерса.
    std::size_t pre = 0;
    while (pre < a.size() && pre < b.size() && a[pre] == b[pre]) ++pre;
    std::size_t suf = 0;
    while (suf < a.size() - pre && suf < b.size() - pre && a[a.size() - 1 - suf] == b[b.size() - 1 - suf]) ++suf;
    const auto n = static_cast<long>(a.size() - pre - suf);
    const auto m = static_cast<long>(b.size() - pre - suf);
    if (n == 0 || m == 0) {
        emit(out, pre, pre + static_cast<std::size_t>(n), pre, pre + static_cast<std::size_t>(m));
        return out;
    }
    // Хеши строк: сравнение — по хешу, затем по содержимому.
    std::vector<std::size_t> ha(static_cast<std::size_t>(n));
    std::vector<std::size_t> hb(static_cast<std::size_t>(m));
    for (long i = 0; i < n; ++i) ha[static_cast<std::size_t>(i)] = std::hash<std::string_view>{}(a[pre + static_cast<std::size_t>(i)]);
    for (long j = 0; j < m; ++j) hb[static_cast<std::size_t>(j)] = std::hash<std::string_view>{}(b[pre + static_cast<std::size_t>(j)]);
    const auto eq = [&](long x, long y) {
        return ha[static_cast<std::size_t>(x)] == hb[static_cast<std::size_t>(y)] &&
               a[pre + static_cast<std::size_t>(x)] == b[pre + static_cast<std::size_t>(y)];
    };

    // Майерс: v[k] — дальняя x на диагонали k; след — для обратного прохода.
    const long max_d = std::min(n + m, static_cast<long>(max_edits));
    const long off = max_d + 1;
    std::vector<long> v(static_cast<std::size_t>((2 * off) + 1), 0);
    std::vector<std::vector<long>> trace;
    long found = -1;
    for (long d = 0; d <= max_d && found < 0; ++d) {
        trace.push_back(v);
        for (long k = -d; k <= d; k += 2) {
            const auto ki = static_cast<std::size_t>(k + off);
            long x = (k == -d || (k != d && v[ki - 1] < v[ki + 1])) ? v[ki + 1] : v[ki - 1] + 1;
            long y = x - k;
            while (x < n && y < m && eq(x, y)) {
                ++x;
                ++y;
            }
            v[ki] = x;
            if (x >= n && y >= m) {
                found = d;
                break;
            }
        }
    }
    if (found < 0) {  // слишком много правок — одним куском
        emit(out, pre, pre + static_cast<std::size_t>(n), pre, pre + static_cast<std::size_t>(m));
        return out;
    }
    // Обратный проход: правки по одной (удаление строки a или вставка строки b), с конца.
    struct Edit {
        bool del;
        long x;  // удаление — строка a; вставка — место в a
        long y;  // вставка — строка b; удаление — место в b
    };
    std::vector<Edit> edits;
    long x = n;
    long y = m;
    for (long d = found; d > 0; --d) {
        const std::vector<long>& pv = trace[static_cast<std::size_t>(d)];  // состояние до шага d
        const long k = x - y;
        const auto ki = static_cast<std::size_t>(k + off);
        const bool down = k == -d || (k != d && pv[ki - 1] < pv[ki + 1]);
        const long pk = down ? k + 1 : k - 1;
        const long px = pv[static_cast<std::size_t>(pk + off)];
        const long py = px - pk;
        // Змея (общие строки) после правки шага d.
        const long sx = down ? px : px + 1;
        const long sy = down ? py + 1 : py;
        while (x > sx && y > sy) {
            --x;
            --y;
        }
        edits.push_back(down ? Edit{false, px, py} : Edit{true, px, py});
        x = px;
        y = py;
    }
    std::ranges::reverse(edits);
    // Сгруппировать соседние правки в куски: между ними нет общих строк.
    std::size_t i = 0;
    while (i < edits.size()) {
        const long a0 = edits[i].x;
        const long b0 = edits[i].y;
        long a1 = a0;
        long b1 = b0;
        while (i < edits.size()) {
            const Edit& e = edits[i];
            if (e.del) {
                if (e.x != a1 || e.y != b1) break;
                ++a1;
            } else {
                if (e.y != b1 || e.x != a1) break;
                ++b1;
            }
            ++i;
        }
        emit(out, pre + static_cast<std::size_t>(a0), pre + static_cast<std::size_t>(a1),
             pre + static_cast<std::size_t>(b0), pre + static_cast<std::size_t>(b1));
    }
    return out;
}

}  // namespace b3ed
