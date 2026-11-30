// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Кодировки файлов.
//
// Внутреннее представление текста — UTF-8. Политика: не терять данные молча.
//  * UTF-8 (с BOM или без) хранится как есть, включая невалидные байты: они
//    сохранятся обратно байт в байт. Валидность — лишь флаг для UI.
//  * UTF-16 LE/BE (только с BOM) перекодируется в UTF-8. Непарные суррогаты и
//    оборванный последний байт заменяются на U+FFFD, и выставляется флаг lossy.
//
// TODO(фаза 1+): однобайтовые кодировки (CP1251, KOI8-R, Latin-1) и эвристика
// для UTF-16 без BOM.

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

#include "core/result.hpp"

namespace b3ed {

enum class Encoding { Utf8, Utf16LE, Utf16BE };

std::string_view to_string(Encoding e) noexcept;

struct DetectedEncoding {
    Encoding encoding = Encoding::Utf8;
    bool bom = false;
};

// Определение по BOM. Без BOM считаем UTF-8.
DetectedEncoding detect_encoding(std::string_view bytes) noexcept;

// BOM для кодировки (для Utf8 — EF BB BF).
std::string_view bom_bytes(Encoding e) noexcept;

// Похоже ли содержимое на бинарный файл (NUL-байт в начале файла).
// Для UTF-16 не применять: там NUL — обычное дело.
bool looks_binary(std::string_view bytes) noexcept;

struct DecodeResult {
    std::string utf8;
    bool lossy = false;  // были невосстановимые последовательности (заменены на U+FFFD)
};

// UTF-16 (без BOM) → UTF-8. Для Encoding::Utf8 возвращает копию как есть.
DecodeResult decode_to_utf8(std::string_view bytes, Encoding from);
Result<DecodeResult> decode_to_utf8(std::string_view bytes, Encoding from,
                                    const std::function<bool()>& cancelled);

// Потоковое кодирование UTF-8 → целевая кодировка. Вход можно подавать
// произвольными кусками: многобайтовый символ на границе кусков склеивается.
//
//   Utf8Encoder enc(Encoding::Utf16LE);
//   for (chunk : chunks) enc.feed(chunk, out);
//   enc.finish(out);
class Utf8Encoder {
public:
    explicit Utf8Encoder(Encoding to) noexcept : to_(to) {}

    void feed(std::string_view in, std::string& out);
    void finish(std::string& out);

    // Встретились невалидные UTF-8 последовательности, которые нельзя выразить
    // в целевой кодировке (для Utf8 никогда не выставляется — байты идут как есть).
    bool lossy() const noexcept { return lossy_; }

private:
    void emit(char32_t cp, std::string& out);

    Encoding to_;
    char carry_[4] = {};
    std::size_t carry_len_ = 0;
    bool lossy_ = false;
};

}  // namespace b3ed
