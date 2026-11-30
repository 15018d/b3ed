// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Переводы строк.
//
// Внутри документа строки всегда разделяются только '\n'. При загрузке CRLF и
// одиночные CR приводятся к LF, а стиль файла запоминается; при сохранении LF
// разворачивается обратно в стиль документа. Смешанные окончания приводятся к
// преобладающему — UI должен предупредить об этом (LineEndingStats::mixed()).

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

#include "core/result.hpp"

namespace b3ed {

enum class LineEnding { LF, CRLF, CR };

std::string_view to_string(LineEnding e) noexcept;
std::string_view line_ending_chars(LineEnding e) noexcept;  // "\n", "\r\n", "\r"

// Окончание строк по умолчанию для новых файлов (LF).
constexpr LineEnding native_line_ending() noexcept {
    return LineEnding::LF;
}

struct LineEndingStats {
    std::size_t lf = 0;
    std::size_t crlf = 0;
    std::size_t cr = 0;

    std::size_t total() const noexcept { return lf + crlf + cr; }
    bool mixed() const noexcept { return (lf > 0) + (crlf > 0) + (cr > 0) > 1; }
    // Преобладающий стиль; при равенстве — LF > CRLF > CR; без переводов строк — fallback.
    LineEnding dominant(LineEnding fallback) const noexcept;
};

LineEndingStats count_line_endings(std::string_view text) noexcept;

// Приводит все окончания к '\n' на месте. Возвращает статистику исходного текста.
LineEndingStats normalize_to_lf(std::string& text);
Result<LineEndingStats> count_line_endings(std::string_view text,
                                           const std::function<bool()>& cancelled);
// Отмена допускает частичное сжатие временного буфера; живой текст сюда не передают.
Result<LineEndingStats> normalize_to_lf(std::string& text, const std::function<bool()>& cancelled);

// Дописывает в out текст (с окончаниями '\n'), заменяя '\n' на окончания style.
// Без состояния: можно вызывать для кусков в любом порядке.
void append_converted(std::string& out, std::string_view lf_text, LineEnding style);

}  // namespace b3ed
