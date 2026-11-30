// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/encoding.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "core/utf8.hpp"

namespace b3ed {
namespace {

constexpr std::string_view kBomUtf8 = "\xEF\xBB\xBF";
constexpr std::string_view kBomUtf16LE = "\xFF\xFE";
constexpr std::string_view kBomUtf16BE = "\xFE\xFF";

// Сколько байт должно быть в последовательности с таким ведущим байтом (0 — невалидный).
std::size_t sequence_length(unsigned char lead) noexcept {
    if (lead < 0x80) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 0;
}

// s — начало многобайтовой последовательности, которой не хватает байт до конца?
bool is_incomplete_sequence(std::string_view s) noexcept {
    if (s.empty()) return false;
    const std::size_t need = sequence_length(static_cast<unsigned char>(s[0]));
    if (need <= s.size()) return false;
    return std::all_of(s.begin() + 1, s.end(),
                       [](char c) { return utf8::is_continuation(static_cast<unsigned char>(c)); });
}

bool is_lossy_decode(const utf8::Decoded& d) noexcept {
    // Настоящий U+FFFD в тексте занимает 3 байта; len == 1 — признак ошибки.
    return d.cp == utf8::kReplacement && d.len == 1;
}

void append_utf16_unit(std::string& out, uint16_t unit, bool big_endian) {
    const char lo = static_cast<char>(unit & 0xFF);
    const char hi = static_cast<char>(unit >> 8);
    if (big_endian) {
        out.push_back(hi);
        out.push_back(lo);
    } else {
        out.push_back(lo);
        out.push_back(hi);
    }
}

}  // namespace

std::string_view to_string(Encoding e) noexcept {
    switch (e) {
        case Encoding::Utf8: return "UTF-8";
        case Encoding::Utf16LE: return "UTF-16 LE";
        case Encoding::Utf16BE: return "UTF-16 BE";
    }
    return "?";
}

DetectedEncoding detect_encoding(std::string_view bytes) noexcept {
    if (bytes.starts_with(kBomUtf8)) return {Encoding::Utf8, true};
    if (bytes.starts_with(kBomUtf16LE)) return {Encoding::Utf16LE, true};
    if (bytes.starts_with(kBomUtf16BE)) return {Encoding::Utf16BE, true};
    return {Encoding::Utf8, false};
}

std::string_view bom_bytes(Encoding e) noexcept {
    switch (e) {
        case Encoding::Utf8: return kBomUtf8;
        case Encoding::Utf16LE: return kBomUtf16LE;
        case Encoding::Utf16BE: return kBomUtf16BE;
    }
    return {};
}

bool looks_binary(std::string_view bytes) noexcept {
    // Та же эвристика, что у git: NUL в первых 8000 байтах.
    const std::size_t n = std::min<std::size_t>(bytes.size(), 8000);
    return std::memchr(bytes.data(), '\0', n) != nullptr;
}

DecodeResult decode_to_utf8(std::string_view bytes, Encoding from) {
    return decode_to_utf8(bytes, from, {}).value();
}

Result<DecodeResult> decode_to_utf8(std::string_view bytes, Encoding from,
                                    const std::function<bool()>& cancelled) {
    if (cancelled && cancelled()) return Error{ECANCELED, "Decoding cancelled"};
    DecodeResult r;
    if (from == Encoding::Utf8) {
        r.utf8.assign(bytes);
        return r;
    }

    const bool be = from == Encoding::Utf16BE;
    const auto unit_at = [&](std::size_t i) -> uint16_t {
        const auto b0 = static_cast<unsigned char>(bytes[i]);
        const auto b1 = static_cast<unsigned char>(bytes[i + 1]);
        return static_cast<uint16_t>(be ? (b0 << 8) | b1 : (b1 << 8) | b0);
    };

    r.utf8.reserve(std::min<std::size_t>(bytes.size() + (bytes.size() / 2), 65536));
    std::size_t checkpoint = 0;
    const std::size_t n = bytes.size() & ~std::size_t{1};
    for (std::size_t i = 0; i < n;) {
        if (i >= checkpoint) {
            if (cancelled && cancelled()) return Error{ECANCELED, "Decoding cancelled"};
            checkpoint = i + 65536;
        }
        const uint16_t u = unit_at(i);
        i += 2;
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i < n) {
                const uint16_t lo = unit_at(i);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    i += 2;
                    utf8::append(r.utf8, 0x10000 + ((char32_t{u} - 0xD800) << 10) +
                                             (char32_t{lo} - 0xDC00));
                    continue;
                }
            }
            utf8::append(r.utf8, utf8::kReplacement);
            r.lossy = true;
        } else if (u >= 0xDC00 && u <= 0xDFFF) {
            utf8::append(r.utf8, utf8::kReplacement);
            r.lossy = true;
        } else {
            utf8::append(r.utf8, u);
        }
    }
    if (bytes.size() % 2 != 0) {  // оборванный последний code unit
        utf8::append(r.utf8, utf8::kReplacement);
        r.lossy = true;
    }
    return r;
}

// ------------------------------------------------------------------ Utf8Encoder

void Utf8Encoder::emit(char32_t cp, std::string& out) {
    switch (to_) {
        case Encoding::Utf8:
            utf8::append(out, cp);
            break;
        case Encoding::Utf16LE:
        case Encoding::Utf16BE: {
            const bool be = to_ == Encoding::Utf16BE;
            if (cp >= 0x10000) {
                const char32_t v = cp - 0x10000;
                append_utf16_unit(out, static_cast<uint16_t>(0xD800 + (v >> 10)), be);
                append_utf16_unit(out, static_cast<uint16_t>(0xDC00 + (v & 0x3FF)), be);
            } else {
                append_utf16_unit(out, static_cast<uint16_t>(cp), be);
            }
            break;
        }
    }
}

void Utf8Encoder::feed(std::string_view in, std::string& out) {
    if (to_ == Encoding::Utf8) {  // байты как есть, включая невалидные
        out.append(in);
        return;
    }

    // Сначала досклеиваем символ, начатый в прошлом куске.
    if (carry_len_ > 0) {
        char buf[8];
        std::memcpy(buf, carry_, carry_len_);
        const std::size_t take = std::min<std::size_t>(in.size(), 4 - carry_len_);
        std::memcpy(buf + carry_len_, in.data(), take);
        const std::string_view joined(buf, carry_len_ + take);

        if (is_incomplete_sequence(joined)) {  // и этого куска не хватило
            std::memcpy(carry_ + carry_len_, in.data(), take);
            carry_len_ += take;
            return;
        }
        const utf8::Decoded d = utf8::decode(joined, 0);
        if (is_lossy_decode(d)) {
            // Битая последовательность. Для инвариантности к разрезанию поступаем так же,
            // как decode() на цельном тексте: ведущий байт и каждый следующий за ним
            // байт продолжения дают по U+FFFD. Вход `in` разбираем заново с начала.
            for (std::size_t k = 0; k < carry_len_; ++k) emit(utf8::kReplacement, out);
            lossy_ = true;
            carry_len_ = 0;
        } else {
            emit(d.cp, out);
            in.remove_prefix(d.len - carry_len_);
            carry_len_ = 0;
        }
    }

    for (std::size_t i = 0; i < in.size();) {
        const std::string_view rest = in.substr(i);
        if (rest.size() < 4 && is_incomplete_sequence(rest)) {
            std::memcpy(carry_, rest.data(), rest.size());
            carry_len_ = rest.size();
            return;
        }
        const utf8::Decoded d = utf8::decode(in, i);
        if (is_lossy_decode(d)) lossy_ = true;
        emit(d.cp, out);
        i += d.len;
    }
}

void Utf8Encoder::finish(std::string& out) {
    if (carry_len_ > 0) {  // файл кончился посреди символа
        emit(utf8::kReplacement, out);
        lossy_ = true;
        carry_len_ = 0;
    }
}

}  // namespace b3ed
