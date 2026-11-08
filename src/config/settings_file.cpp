// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "config/settings_file.hpp"

#include <format>
#include <ranges>

#include "platform/fs.hpp"

namespace b3ed::config {
namespace {

bool is_space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// Позиция первого непробельного символа после pos, пропуская комментарии.
std::size_t skip_space_and_comments(std::string_view s, std::size_t pos) {
    while (pos < s.size()) {
        if (is_space(s[pos])) {
            ++pos;
        } else if (s.substr(pos, 2) == "//") {
            const std::size_t nl = s.find('\n', pos);
            pos = nl == std::string_view::npos ? s.size() : nl;
        } else if (s.substr(pos, 2) == "/*") {
            const std::size_t end = s.find("*/", pos + 2);
            pos = end == std::string_view::npos ? s.size() : end + 2;
        } else {
            break;
        }
    }
    return pos;
}

}  // namespace

Result<std::string> with_setting(std::string_view text, std::string_view key, const json::Value& value) {
    const std::string encoded_key = json::write(json::Value(key));
    const std::string encoded_value = json::write(value, {.indent = 0});
    if (skip_space_and_comments(text, 0) == text.size()) {
        // Пустой файл (или одни комментарии) — новый объект.
        return std::string(text) + std::format("{{\n    {}: {}\n}}\n", encoded_key, encoded_value);
    }

    json::TopLevelSpans spans;
    auto parsed = json::parse(text, {.spans = &spans});
    if (!parsed) return Error{0, parsed.error().message};
    if (!parsed->is_object()) return Error{0, "expected an object at the top level"};

    std::string out(text);
    // Ключ уже есть — заменяем значение на месте (последнее вхождение: оно и действует).
    for (const auto& member : std::views::reverse(spans.members)) {
        if (member.key == key) {
            out.replace(member.value_begin, member.value_end - member.value_begin, encoded_value);
            return out;
        }
    }
    // Новый ключ — перед закрывающей скобкой, в стиле файла (с висячей запятой или без).
    if (spans.members.empty()) {
        out.insert(spans.open_brace + 1, std::format("\n    {}: {}\n", encoded_key, encoded_value));
        return out;
    }
    const std::size_t after_last = spans.members.back().value_end;
    const std::size_t next = skip_space_and_comments(text, after_last);
    if (next < text.size() && text[next] == ',') {
        out.insert(next + 1, std::format("\n    {}: {},", encoded_key, encoded_value));
    } else {
        out.insert(after_last, std::format(",\n    {}: {}", encoded_key, encoded_value));
    }
    return out;
}

Status write_user_setting(const std::filesystem::path& path, std::string_view key, const json::Value& value) {
    std::string text;
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
        auto read = fs::read_file(path);
        if (!read) return read.error();
        text = std::move(*read);
    } else {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return Error{ec.value(), std::format("cannot create '{}': {}", fs::to_utf8(path.parent_path()), ec.message())};
        text = "// b3ed user settings: see `b3ed --print-default-settings` for all options.\n";
    }
    auto updated = with_setting(text, key, value);
    if (!updated) return Error{0, std::format("{}:{}", fs::to_utf8(path), updated.error().message)};
    return fs::write_file_atomic(path, *updated);
}

}  // namespace b3ed::config
