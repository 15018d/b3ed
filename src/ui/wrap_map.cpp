// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/wrap_map.hpp"

#include <algorithm>
#include <cmath>

#include "core/selection.hpp"
#include "core/utf8.hpp"

namespace b3ed::ui {
namespace {

// Сколько байт строки читаем для оценки/раскладки (дальше — как у измерителя: усечение).
constexpr std::size_t kMaxLineBytes = std::size_t{256} * 1024;
constexpr float kEpsilon = 0.01F;
constexpr std::size_t kMaxCachedWraps = 16384;

bool is_space(char c) noexcept { return c == ' ' || c == '\t'; }

// Длина UTF-8 последовательности по ведущему байту (1 — для невалидного/одиночного).
std::size_t sequence_length(unsigned char lead) noexcept {
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 1;
}

}  // namespace

// ------------------------------------------------------------------ LineWrap

std::size_t LineWrap::row_of(std::size_t byte, bool row_end) const noexcept {
    const auto it = std::ranges::upper_bound(starts, byte, std::less<>{}, [](std::uint32_t s) { return std::size_t{s}; });
    const auto row = static_cast<std::size_t>(it - starts.begin()) - 1;
    return row_end && row > 0 && starts[row] == byte ? row - 1 : row;
}

float LineWrap::x_in_row(const LineLayout& layout, std::size_t byte, bool row_end) const noexcept {
    const std::size_t r = row_of(byte, row_end);
    return layout.x_of(byte) - start_x[r] + (r > 0 ? indent : 0);
}

std::size_t LineWrap::hit(const LineLayout& layout, std::size_t row, float x,
                          bool include_end) const noexcept {
    row = std::min(row, rows() - 1);
    const float lx = x - (row > 0 ? indent : 0) + start_x[row];
    const std::size_t begin = starts[row];
    const bool last = row + 1 == rows();
    // Мышь сохраняет привязку к началу следующего ряда; клавиатура может выбрать
    // ту же позицию в конце текущего ряда (Selection::row_end).
    const std::size_t end = last ? layout.carets.back().byte : starts[row + 1];
    std::size_t best = begin;
    float best_d = std::abs(layout.x_of(begin) - lx);
    for (const auto& c : layout.carets) {
        if (c.byte < begin || c.byte > end || (!last && !include_end && c.byte == end)) continue;
        const float d = std::abs(c.x - lx);
        if (d < best_d) {
            best_d = d;
            best = c.byte;
        }
    }
    return best;
}

LineWrap wrap_line(std::string_view line, const LineLayout& layout, float width) {
    LineWrap w;
    w.starts.push_back(0);
    w.start_x.push_back(0);
    if (width <= 0 || layout.width <= width + kEpsilon || layout.carets.size() < 2) return w;

    // Продолжения — с отступом исходной строки (не больше половины ширины).
    std::size_t first_text = 0;
    while (first_text < line.size() && is_space(line[first_text])) ++first_text;
    if (first_text < line.size()) w.indent = std::min(layout.x_of(first_text), width / 2);

    const auto& carets = layout.carets;
    std::size_t row_start = 0;  // индекс каретки начала ряда
    float row_x = 0;
    float avail = width;
    std::size_t last_break = 0;  // индекс каретки сразу после пробела (возможный разрыв)
    std::size_t i = 1;
    while (i < carets.size()) {
        const auto& c = carets[i];
        // Пробелы «висят» за краем ряда: переполнение из-за пробельного символа не рвёт
        // строку — разрыв ставится после всей серии пробелов (как в VS Code/Sublime).
        const bool space_overflow = c.byte > 0 && c.byte <= line.size() && is_space(line[c.byte - 1]);
        if (c.x - row_x > avail + kEpsilon && !space_overflow) {
            // Разрыв: после последнего пробела в ряду, иначе — перед текущим символом.
            std::size_t b = last_break > row_start ? last_break : i - 1;
            if (b <= row_start) b = i;  // графема шире ряда — всё равно продвигаемся
            if (b == i && i + 1 == carets.size()) break;  // последняя графема не создаёт пустой ряд
            w.starts.push_back(carets[b].byte);
            w.start_x.push_back(carets[b].x);
            row_start = b;
            row_x = carets[b].x;
            avail = std::max(width - w.indent, width / 2);
            last_break = 0;
            if (b == i) ++i;  // текущую каретку уже поставили в начало ряда
            continue;         // иначе — перепроверить текущую каретку в новом ряду
        }
        if (i + 1 < carets.size() && c.byte > 0 && c.byte <= line.size() && is_space(line[c.byte - 1]) &&
            !is_space(line[std::min<std::size_t>(c.byte, line.size() - 1)]))
            last_break = i;
        ++i;
    }
    return w;
}

int estimate_cells(char32_t cp) noexcept {
    if ((cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x200B && cp <= 0x200F) || (cp >= 0xFE00 && cp <= 0xFE0F))
        return 0;
    const bool wide = (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
                      (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
                      (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
                      (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x1F300 && cp <= 0x1F64F) ||
                      (cp >= 0x1F900 && cp <= 0x1F9FF) || (cp >= 0x20000 && cp <= 0x3FFFD);
    return wide ? 2 : 1;
}

// ------------------------------------------------------------------ WrapMap

void WrapMap::set_width(float width, const TextSnapshot& text) {
    if (text.size() > kMaxWrappedDocument) width = 0;
    if (std::abs(width - width_) < kEpsilon && (width_ > 0) == (width > 0)) return;
    const bool was_enabled = enabled();
    width_ = std::max(0.0F, width);
    cache_.clear();
    cached_bytes_ = 0;
    if (!enabled()) {
        rows_.clear();
        prefix_.clear();
        lines_ = text.line_count();
        return;
    }
    if (!was_enabled || rows_.size() != text.line_count()) {
        reset(text);
        return;
    }
    // Оценки в ячейках от ширины не зависят — сбрасываем только точные значения.
    std::ranges::fill(exact_, 0);
    prefix_dirty_ = true;
}

void WrapMap::reset(const TextSnapshot& text) {
    cache_.clear();
    cached_bytes_ = 0;
    lines_ = text.line_count();
    if (!enabled()) return;
    rows_.clear();
    rows_.reserve(lines_);
    exact_.assign(lines_, 0);

    // Один потоковый проход по кускам документа, без копирования строк: быстрый путь
    // для ASCII, многобайтовый символ на стыке кусков склеивается через carry.
    const auto tab = static_cast<std::uint32_t>(std::max(1, measurer_->tab_width()));
    std::uint32_t cells = 0;
    char carry[4];
    std::size_t carry_len = 0;
    const auto add_cp = [&](char32_t cp) {
        cells = cp == U'\t' ? ((cells / tab) + 1) * tab : cells + static_cast<std::uint32_t>(estimate_cells(cp));
    };
    // Учесть собранный carry так же, как decode() на цельном тексте: если последовательность
    // битая — ведущий байт и каждый оставшийся байт дают по символу.
    const auto flush_carry = [&] {
        const std::string_view seq(carry, carry_len);
        const utf8::Decoded d = utf8::decode(seq, 0);
        add_cp(d.cp);
        for (std::size_t k = d.len; k < carry_len; ++k) add_cp(utf8::kReplacement);
        carry_len = 0;
    };
    text.for_each_chunk(0, text.size(), [&](std::string_view chunk) {
        std::size_t i = 0;
        if (carry_len > 0) {
            // Досклеиваем символ, начатый раньше. Куски бывают и по одному байту, поэтому
            // carry может копиться через несколько кусков — до длины из ведущего байта.
            const std::size_t need = sequence_length(static_cast<unsigned char>(carry[0]));
            while (carry_len < need && i < chunk.size() && utf8::is_continuation(static_cast<unsigned char>(chunk[i])))
                carry[carry_len++] = chunk[i++];
            if (carry_len < need && i == chunk.size()) return true;  // ждём следующий кусок
            flush_carry();
        }
        while (i < chunk.size()) {
            const auto b = static_cast<unsigned char>(chunk[i]);
            if (b < 0x80) {
                if (b == '\n') {
                    rows_.push_back(cells);
                    cells = 0;
                } else if (b == '\t') {
                    cells = ((cells / tab) + 1) * tab;
                } else {
                    ++cells;
                }
                ++i;
                continue;
            }
            const utf8::Decoded d = utf8::decode(chunk, i);
            // Символ обрезан концом куска: ведущий байт и дальше — только байты продолжения.
            // (Битая последовательность вроде "\xE2\n" — не обрезка: '\n' нельзя увести в carry.)
            const bool truncated =
                d.len == 1 && chunk.size() - i < sequence_length(b) &&
                std::all_of(chunk.begin() + static_cast<std::ptrdiff_t>(i) + 1, chunk.end(),
                            [](char c) { return utf8::is_continuation(static_cast<unsigned char>(c)); });
            if (truncated) {
                carry_len = chunk.size() - i;
                std::copy_n(chunk.data() + i, carry_len, carry);
                break;
            }
            add_cp(d.cp);
            i += d.len;
        }
        return true;
    });
    if (carry_len > 0) flush_carry();  // документ кончился посреди символа
    rows_.push_back(cells);  // последняя строка (после последнего '\n' — возможно, пустая)
    prefix_dirty_ = true;
}

std::uint32_t WrapMap::estimate(const TextSnapshot& text, std::size_t line) {
    // Оценка — ширина строки в ячейках (табы до позиций табуляции). Хранится в rows_
    // как ячейки; в ряды переводится в rebuild_prefix() с текущей шириной.
    const std::size_t start = text.line_start(line);
    const std::size_t len = std::min(text.line_end(line) - start, kMaxLineBytes);
    std::uint32_t cells = 0;
    const auto tab = static_cast<std::uint32_t>(std::max(1, measurer_->tab_width()));
    std::string& s = scratch_;
    s = text.substr(start, len);
    for (std::size_t i = 0; i < s.size();) {
        const utf8::Decoded d = utf8::decode(s, i);
        cells = d.cp == U'\t' ? ((cells / tab) + 1) * tab : cells + static_cast<std::uint32_t>(estimate_cells(d.cp));
        i += d.len;
    }
    return cells;
}

void WrapMap::on_change(const TextSnapshot& before, const TextSnapshot& after, std::span<const TextChange> changes) {
    if (!enabled()) {
        lines_ = after.line_count();
        return;
    }
    if (changes.empty()) return;
    // Затронутый диапазон в координатах «после»: переносим его через каждое изменение
    // и объединяем с новым текстом изменения.
    std::size_t lo = changes.front().offset;
    std::size_t hi = lo;
    bool first = true;
    for (const TextChange& c : changes) {
        if (!first) {
            lo = map_offset(lo, c, Bias::Before);
            hi = map_offset(hi, c, Bias::After);
        }
        lo = std::min(lo, c.offset);
        hi = std::max(hi, c.offset + c.new_length);
        first = false;
    }
    const std::size_t first_line = after.line_of_offset(lo);
    const std::size_t last_line = after.line_of_offset(hi);
    const std::size_t new_count = last_line - first_line + 1;
    const auto delta = static_cast<std::ptrdiff_t>(after.line_count()) - static_cast<std::ptrdiff_t>(before.line_count());
    const auto old_count_signed = static_cast<std::ptrdiff_t>(new_count) - delta;
    if (old_count_signed < 0 || first_line + static_cast<std::size_t>(old_count_signed) > rows_.size()) {
        reset(after);  // защитный путь: не должен случаться, но лучше пересчитать, чем испортить карту
        return;
    }
    const auto old_count = static_cast<std::size_t>(old_count_signed);
    std::vector<std::uint32_t> fresh(new_count);
    for (std::size_t i = 0; i < new_count; ++i) fresh[i] = estimate(after, first_line + i);
    const auto at = static_cast<std::ptrdiff_t>(first_line);
    rows_.erase(rows_.begin() + at, rows_.begin() + at + static_cast<std::ptrdiff_t>(old_count));
    rows_.insert(rows_.begin() + at, fresh.begin(), fresh.end());
    exact_.erase(exact_.begin() + at, exact_.begin() + at + static_cast<std::ptrdiff_t>(old_count));
    exact_.insert(exact_.begin() + at, new_count, 0);
    lines_ = after.line_count();
    prefix_dirty_ = true;
}

void WrapMap::rebuild_prefix() const {
    if (!prefix_dirty_) return;
    prefix_.resize(lines_ + 1);
    const float cell = measurer_->cell_width();
    std::size_t acc = 0;
    for (std::size_t i = 0; i < lines_; ++i) {
        prefix_[i] = acc;
        std::size_t r = exact_[i];
        if (r == 0) {
            const float w = static_cast<float>(rows_[i]) * cell;
            r = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil((w - kEpsilon) / width_)));
        }
        acc += r;
    }
    prefix_[lines_] = acc;
    prefix_dirty_ = false;
}

std::size_t WrapMap::total_rows() const {
    if (!enabled()) return lines_;
    rebuild_prefix();
    return prefix_[lines_];
}

std::size_t WrapMap::first_row(std::size_t line) const {
    if (!enabled()) return line;
    rebuild_prefix();
    return prefix_[std::min(line, lines_)];
}

std::size_t WrapMap::rows_in(std::size_t line) const {
    if (!enabled()) return 1;
    rebuild_prefix();
    line = std::min(line, lines_ - 1);
    return prefix_[line + 1] - prefix_[line];
}

std::size_t WrapMap::line_of_row(std::size_t row) const {
    if (!enabled()) return std::min(row, lines_ - 1);
    rebuild_prefix();
    const auto it = std::upper_bound(prefix_.begin(), prefix_.begin() + static_cast<std::ptrdiff_t>(lines_), row);
    return static_cast<std::size_t>(it - prefix_.begin()) - 1;
}

const LineWrap& WrapMap::wrap(const TextSnapshot& text, std::size_t line) {
    if (!enabled()) {
        single_ = LineWrap{{0}, {0}, 0};
        return single_;
    }
    const std::size_t start = text.line_start(line);
    scratch_ = text.substr(start, std::min(text.line_end(line) - start, kMaxLineBytes));
    auto it = cache_.find(scratch_);
    if (it == cache_.end()) {
        const LineLayout& layout = measurer_->layout(scratch_);
        auto wrapped = wrap_line(scratch_, layout, width_);
        std::string key(scratch_);
        const auto bytes = sizeof(std::pair<const std::string, LineWrap>) + key.capacity() + 1 +
            (wrapped.starts.capacity() * sizeof(std::uint32_t)) + (wrapped.start_x.capacity() * sizeof(float));
        if (cache_.size() >= kMaxCachedWraps || bytes > kMaxCacheBytes - cached_bytes_) {
            cache_.clear();
            cached_bytes_ = 0;
        }
        cached_bytes_ += bytes;
        it = cache_.emplace(std::move(key), std::move(wrapped)).first;
    }
    const auto rows = static_cast<std::uint32_t>(it->second.rows());
    if (line < exact_.size() && exact_[line] != rows) {
        exact_[line] = rows;
        prefix_dirty_ = true;
    }
    return it->second;
}

}  // namespace b3ed::ui
