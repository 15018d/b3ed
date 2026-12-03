// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Мягкий перенос строк: отображение строк документа в визуальные ряды и обратно.
//
// Число рядов строки сначала ОЦЕНИВАЕТСЯ без шейпинга (по ячейкам: табы, широкие
// символы CJK = 2, комбинируемые знаки = 0) — это один дешёвый проход по байтам.
// Точное разбиение считается по раскладке (LineLayout) только для строк, которые
// реально понадобились (видимые, курсор), и уточняет число рядов.
//
// Геометрия: префиксные суммы рядов (пересчитываются лениво — один раз после пачки
// правок); first_row(line) — O(1), line_of_row(row) — O(log n). Правки обновляют
// только затронутый диапазон строк.
//
// Ширина 0 — перенос выключен: у каждой строки ровно один ряд, без массивов.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/piece_tree.hpp"
#include "core/text_change.hpp"
#include "ui/text_layout.hpp"

namespace b3ed::ui {

// Разбиение одной строки на ряды.
struct LineWrap {
    // Начала рядов (байтовые смещения в строке); первый — 0.
    std::vector<std::uint32_t> starts;
    // x (в раскладке строки) начала каждого ряда.
    std::vector<float> start_x;
    // Отступ рядов-продолжений (пиксели).
    float indent = 0;

    std::size_t rows() const noexcept { return starts.size(); }
    // На границе рядов row_end выбирает предыдущий ряд; иначе — следующий.
    std::size_t row_of(std::size_t byte, bool row_end = false) const noexcept;
    // x каретки внутри её ряда (с учётом отступа продолжения).
    float x_in_row(const LineLayout& layout, std::size_t byte, bool row_end = false) const noexcept;
    // Байт под x в ряду row; include_end разрешает правую границу непоследнего ряда.
    std::size_t hit(const LineLayout& layout, std::size_t row, float x,
                    bool include_end = false) const noexcept;
};

// Разбить раскладку строки на ряды ширины width (жадно, разрывы — после пробелов).
LineWrap wrap_line(std::string_view line, const LineLayout& layout, float width);

// Ширина символа в ячейках для оценки: 0 — комбинируемые, 2 — широкие (CJK, эмодзи).
int estimate_cells(char32_t cp) noexcept;

class WrapMap {
public:
    // Выше этого размера документа перенос выключается (как «large file optimizations»).
    static constexpr std::size_t kMaxWrappedDocument = std::size_t{64} << 20;

    static constexpr std::size_t kMaxCacheBytes = std::size_t{8} << 20U;
    std::size_t cached_bytes() const noexcept { return cached_bytes_; }

    explicit WrapMap(TextMeasurer& measurer) noexcept : measurer_(&measurer) {}

    // Ширина переноса в пикселях (0 — без переноса). Сбрасывает оценки.
    void set_width(float width, const TextSnapshot& text);
    float width() const noexcept { return width_; }
    bool enabled() const noexcept { return width_ > 0; }

    // Полный пересчёт (смена шрифта, загрузка документа).
    void reset(const TextSnapshot& text);
    // Документ изменился: before/after — снапшоты до и после, changes — последовательные.
    void on_change(const TextSnapshot& before, const TextSnapshot& after, std::span<const TextChange> changes);

    std::size_t total_rows() const;
    std::size_t first_row(std::size_t line) const;   // первый ряд строки
    std::size_t rows_in(std::size_t line) const;     // число рядов строки (оценка или точное)
    std::size_t line_of_row(std::size_t row) const;  // строка, которой принадлежит ряд

    // Точное разбиение строки (раскладывает её через измеритель и уточняет число рядов).
    // Ссылка действительна до следующего wrap/reset/set_width.
    const LineWrap& wrap(const TextSnapshot& text, std::size_t line);

private:
    std::uint32_t estimate(const TextSnapshot& text, std::size_t line);
    void rebuild_prefix() const;
    void set_rows(std::size_t line, std::uint32_t rows);

    TextMeasurer* measurer_;
    float width_ = 0;
    std::size_t lines_ = 1;
    std::vector<std::uint32_t> rows_;             // оценка ширины строки в ячейках (при enabled())
    std::vector<std::uint32_t> exact_;            // точное число рядов (0 — ещё не считали)
    mutable std::vector<std::size_t> prefix_;     // prefix_[i] — первый ряд строки i
    mutable bool prefix_dirty_ = true;
    std::unordered_map<std::string, LineWrap> cache_;  // по тексту строки (при текущей ширине)
    std::size_t cached_bytes_ = 0;
    LineWrap single_;                                  // перенос выключен: один ряд
    std::string scratch_;
};

}  // namespace b3ed::ui
