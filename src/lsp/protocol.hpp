// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Основа протокола LSP без процессов и окна: кадры JSON-RPC ("Content-Length: N\r\n\r\n"
// + JSON), URI файлов, позиции. Тестируется без сервера.
//
// Позиции: LSP считает колонки в кодовых единицах кодировки, о которой договорились при
// initialize (positionEncoding): utf-8 — байты (как внутри редактора, дёшево), utf-16 —
// по умолчанию протокола. Мы предлагаем utf-8, сервер может ответить utf-16.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "core/json.hpp"
#include "core/piece_tree.hpp"

namespace b3ed::lsp {

// ---- кадры JSON-RPC
std::string encode_message(const json::Value& message);

// Разбор входящего потока: куски байт в любом разбиении → целые сообщения.
class MessageReader {
public:
    std::size_t buffered_bytes() const noexcept { return buffer_.size(); }
    void feed(std::string_view data) { buffer_.append(data); }
    // Следующее сообщение; nullopt — данных пока не хватает. Ошибка разбора кадра —
    // Error (поток испорчен: сервер пишет не протокол — например, в stdout вывел лог).
    Result<std::optional<json::Value>> next();

private:
    std::string buffer_;
};

// ---- URI
std::string uri_from_path(const std::filesystem::path& path);
std::optional<std::filesystem::path> path_from_uri(std::string_view uri);

// ---- позиции
enum class Encoding : std::uint8_t { kUtf8, kUtf16 };

json::Value to_position(const TextSnapshot& text, std::size_t offset, Encoding enc);
// {"line", "character"} → смещение (за концом — обрезается до конца строки/текста).
std::optional<std::size_t> from_position(const TextSnapshot& text, const json::Value& position, Encoding enc);
json::Value to_range(const TextSnapshot& text, std::size_t start, std::size_t end, Encoding enc);
struct OffsetRange {
    std::size_t start = 0;
    std::size_t end = 0;
};
std::optional<OffsetRange> from_range(const TextSnapshot& text, const json::Value& range, Encoding enc);

// Общие параметры запросов к документу; дополнительные поля добавляет вызывающий код.
json::Object document_params(std::string_view uri);
json::Object position_params(std::string_view uri, const TextSnapshot& text,
                             std::size_t offset, Encoding enc);

// Строка или {"kind", "value"} / MarkedString[] (hover) → обычный текст: markdown-разметка
// блоков кода снимается, остальное — как есть.
std::string plain_text(const json::Value& content);

}  // namespace b3ed::lsp
