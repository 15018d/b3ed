// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Раскладка строки текста: где стоят глифы и где может стоять каретка.
//
// TextMeasurer — интерфейс, через который логика редактора (EditorController)
// узнаёт геометрию текста, не зная о шрифтах и GPU. Реализации:
//  * FontMeasurer — настоящий шейпинг (HarfBuzz) с кешем;
//  * CellMeasurer — моноширинная сетка (тесты, headless-режимы).
//
// Ограничения (TODO): только письмо слева направо (без bidi); каретка внутри
// многосимвольного кластера (лигатура "->") ставится интерполяцией по ширине кластера.

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace b3ed::ui {

struct LineLayout {
    // Допустимые позиции каретки: байтовое смещение в строке и x (пиксели от начала
    // строки). Отсортированы по byte; первая — 0, последняя — длина строки.
    struct Caret {
        std::uint32_t byte = 0;
        float x = 0;
    };
    // Глиф для отрисовки (индекс глифа в шрифте и позиция пера).
    struct Glyph {
        std::uint32_t id = 0;
        float x = 0;
        float y_offset = 0;
        std::uint16_t font = 0;  // индекс шрифта в наборе (0 — основной, иначе запасной)
        std::uint32_t byte = 0;  // начало кластера в строке (байт): по нему — цвет подсветки
    };

    std::vector<Caret> carets;
    std::vector<Glyph> glyphs;
    float width = 0;
    bool truncated = false;  // строка длиннее предела раскладки: показана только её начало
    // В строке есть текст справа налево: x кареток не монотонен по byte.
    // TODO(bidi): переупорядочивание прогонов по UAX #9 — сейчас прогоны идут в логическом порядке.
    bool has_rtl = false;

    // x позиции каретки на байте byte (внутри кластера — x начала кластера).
    float x_of(std::size_t byte) const noexcept;
    // Ближайшая к x позиция каретки (байтовое смещение).
    std::size_t hit(float x) const noexcept;
};

class TextMeasurer {
public:
    TextMeasurer() = default;
    TextMeasurer(const TextMeasurer&) = delete;
    TextMeasurer& operator=(const TextMeasurer&) = delete;
    TextMeasurer(TextMeasurer&&) = delete;
    TextMeasurer& operator=(TextMeasurer&&) = delete;
    virtual ~TextMeasurer() = default;

    // Раскладка строки без '\n'. Ссылка действительна до следующего вызова layout()
    // (реализации кешируют результаты).
    virtual const LineLayout& layout(std::string_view line) = 0;
    virtual float line_height() const = 0;
    virtual float cell_width() const = 0;  // ширина «ячейки» (табы, отступы, поля)
    virtual int tab_width() const = 0;     // ширина таба в ячейках
    virtual void set_tab_width(int tab_width) = 0;
};

// Моноширинная сетка: каждая кодовая точка — одна ячейка, таб — до следующей позиции
// табуляции. Без шрифтов — для тестов и как запасной вариант.
class CellMeasurer final : public TextMeasurer {
public:
    CellMeasurer(float cell_width, float line_height, int tab_width = 4) noexcept
        : cell_(cell_width), line_height_(line_height), tab_width_(tab_width) {}

    const LineLayout& layout(std::string_view line) override;
    float line_height() const override { return line_height_; }
    float cell_width() const override { return cell_; }
    int tab_width() const override { return tab_width_; }
    void set_tab_width(int tab_width) override { tab_width_ = tab_width; }

private:
    float cell_;
    float line_height_;
    int tab_width_;
    LineLayout scratch_;
};

// Следующая позиция табуляции после x (если до неё меньше полуячейки — через одну,
// как в терминалах и Sublime).
float next_tab_stop(float x, float cell_width, int tab_width) noexcept;

}  // namespace b3ed::ui
