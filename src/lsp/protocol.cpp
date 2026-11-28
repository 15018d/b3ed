// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/protocol.hpp"

#include <algorithm>
#include <charconv>
#include <format>

#include "core/text_position.hpp"
#include "core/utf8.hpp"
#include "platform/fs.hpp"

namespace b3ed::lsp {
namespace {

constexpr std::size_t kMaxMessage = std::size_t{256} << 20U;  // защита от бессмысленного Content-Length

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool iequals(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::ranges::equal(a, b, [](char x, char y) { return lower(x) == lower(y); });
}

int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

std::string encode_message(const json::Value& message) {
    const std::string body = json::write(message, {.indent = 0});
    std::string out = std::format("Content-Length: {}\r\n\r\n", body.size());
    out += body;
    return out;
}

Result<std::optional<json::Value>> MessageReader::next() {
    const std::size_t header_end = buffer_.find("\r\n\r\n");
    if (header_end == std::string::npos) {
        if (buffer_.size() > 8192) return Error{0, "LSP: no message header in the server output"};
        return std::optional<json::Value>{};
    }
    std::optional<std::size_t> length;
    std::string_view headers(buffer_.data(), header_end);
    while (!headers.empty()) {
        const std::size_t eol = headers.find("\r\n");
        const std::string_view line = headers.substr(0, eol);
        headers = eol == std::string_view::npos ? std::string_view() : headers.substr(eol + 2);
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos) return Error{0, std::format("LSP: bad header '{}'", line)};
        std::string_view value = line.substr(colon + 1);
        while (!value.empty() && value.front() == ' ') value.remove_prefix(1);
        if (iequals(line.substr(0, colon), "Content-Length")) {
            std::size_t n = 0;
            const auto [p, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
            if (ec != std::errc() || p != value.data() + value.size() || n > kMaxMessage)
                return Error{0, std::format("LSP: bad Content-Length '{}'", value)};
            length = n;
        }
    }
    if (!length) return Error{0, "LSP: message without Content-Length"};
    const std::size_t body_start = header_end + 4;
    if (buffer_.size() - body_start < *length) return std::optional<json::Value>{};
    auto parsed = json::parse(std::string_view(buffer_).substr(body_start, *length),
                              {.allow_comments = false, .allow_trailing_commas = false});
    buffer_.erase(0, body_start + *length);
    if (!parsed) return Error{0, std::format("LSP: bad JSON from the server: {}", parsed.error().message)};
    return std::optional<json::Value>(std::move(*parsed));
}

// ---------------------------------------------------------------------------- URI

std::string uri_from_path(const std::filesystem::path& path) {
    std::error_code ec;
#ifdef _WIN32
    // libstdc++ пока не распознаёт UNC root-name; нормализация теряет сервер.
    const auto native = fs::to_generic_utf8(path);
    const std::string p = native.starts_with("//") ? native
        : fs::to_generic_utf8(std::filesystem::absolute(path, ec).lexically_normal());
#else
    const std::string p = fs::to_generic_utf8(std::filesystem::absolute(path, ec).lexically_normal());
#endif
    static constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string out = "file://";
#ifdef _WIN32
    if (!p.starts_with("//")) out += '/';
    const std::string_view encoded = p.starts_with("//") ? std::string_view(p).substr(2) : std::string_view(p);
#else
    const std::string_view encoded = p;
#endif
    for (const char ch : encoded) {
        const auto c = static_cast<unsigned char>(ch);
        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                          std::string_view("/-._~:").find(ch) != std::string_view::npos;
        if (safe) {
            out.push_back(ch);
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4U]);
            out.push_back(kHex[c & 0xFU]);
        }
    }
    return out;
}

std::optional<std::filesystem::path> path_from_uri(std::string_view uri) {
    if (!iequals(uri.substr(0, 7), "file://")) return std::nullopt;
    uri.remove_prefix(7);
    const std::size_t slash = uri.find('/');  // file://host/path — хост пропускаем
    if (slash == std::string_view::npos) return std::nullopt;
#ifdef _WIN32
    const auto host = uri.substr(0, slash);
#endif
    uri.remove_prefix(slash);
    std::string out;
    for (std::size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size() && hex(uri[i + 1]) >= 0 && hex(uri[i + 2]) >= 0) {
            out.push_back(static_cast<char>((hex(uri[i + 1]) * 16) + hex(uri[i + 2])));
            i += 2;
        } else {
            out.push_back(uri[i]);
        }
    }
#ifdef _WIN32
    if (!host.empty() && !iequals(host, "localhost")) out = "//" + std::string(host) + out;
    else if (out.size() >= 3 && out[0] == '/' && out[2] == ':') out.erase(0, 1);
#endif
    if (out.find('\0') != std::string::npos || !utf8::is_valid(out)) return std::nullopt;
    return fs::from_utf8(out);
}

// ------------------------------------------------------------------------- позиции

json::Value to_position(const TextSnapshot& text, std::size_t offset, Encoding enc) {
    const TextPosition p = position_of(text, offset);
    const std::size_t character = enc == Encoding::kUtf8 ? p.column : utf16_column(text, p);
    json::Object o;
    o.set("line", static_cast<std::int64_t>(p.line));
    o.set("character", static_cast<std::int64_t>(character));
    return o;
}

std::optional<std::size_t> from_position(const TextSnapshot& text, const json::Value& position, Encoding enc) {
    const json::Value* line = position.find("line");
    const json::Value* character = position.find("character");
    const std::optional<std::int64_t> li = line ? line->as_integer() : std::nullopt;
    const std::optional<std::int64_t> ci = character ? character->as_integer() : std::nullopt;
    if (!li || !ci || *li < 0 || *ci < 0) return std::nullopt;
    const auto l = static_cast<std::size_t>(*li);
    const auto c = static_cast<std::size_t>(*ci);
    if (l >= text.line_count()) return text.size();
    const TextPosition p = enc == Encoding::kUtf8 ? TextPosition{l, c} : position_from_utf16(text, l, c);
    return offset_of(text, p);
}

json::Value to_range(const TextSnapshot& text, std::size_t start, std::size_t end, Encoding enc) {
    json::Object o;
    o.set("start", to_position(text, start, enc));
    o.set("end", to_position(text, end, enc));
    return o;
}

std::optional<OffsetRange> from_range(const TextSnapshot& text, const json::Value& range, Encoding enc) {
    const json::Value* s = range.find("start");
    const json::Value* e = range.find("end");
    if (!s || !e) return std::nullopt;
    const auto a = from_position(text, *s, enc);
    const auto b = from_position(text, *e, enc);
    if (!a || !b) return std::nullopt;
    return OffsetRange{std::min(*a, *b), std::max(*a, *b)};
}

json::Object document_params(std::string_view uri) {
    json::Object document;
    document.set("uri", uri);
    json::Object params;
    params.set("textDocument", std::move(document));
    return params;
}

json::Object position_params(std::string_view uri, const TextSnapshot& text,
                             std::size_t offset, Encoding enc) {
    auto params = document_params(uri);
    params.set("position", to_position(text, offset, enc));
    return params;
}

std::string plain_text(const json::Value& content) {
    if (const std::string* s = content.as_string()) return *s;
    if (const json::Array* a = content.as_array()) {
        std::string out;
        for (const json::Value& v : *a) {
            if (!out.empty()) out += "\n\n";
            out += plain_text(v);
        }
        return out;
    }
    const json::Value* value = content.find("value");
    const std::string* text = value ? value->as_string() : nullptr;
    if (!text) return {};
    // Markdown: строки-ограды блоков кода (```lang) — прочь; остальное читается и так.
    std::string out;
    std::string_view rest = *text;
    while (!rest.empty()) {
        const std::size_t nl = rest.find('\n');
        const std::string_view line = rest.substr(0, nl);
        rest = nl == std::string_view::npos ? std::string_view() : rest.substr(nl + 1);
        if (line.starts_with("```")) continue;
        out += line;
        out.push_back('\n');
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}

}  // namespace b3ed::lsp
