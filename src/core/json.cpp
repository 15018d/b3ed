// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/json.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>

#include "core/utf8.hpp"

namespace b3ed::json {

// ------------------------------------------------------------------- Object

const Value* Object::find(std::string_view key) const noexcept {
    for (const auto& [k, v] : members_)
        if (k == key) return &v;
    return nullptr;
}

Value* Object::find(std::string_view key) noexcept {
    for (auto& [k, v] : members_)
        if (k == key) return &v;
    return nullptr;
}

Value& Object::set(std::string key, Value value) {
    if (Value* existing = find(key)) {
        *existing = std::move(value);
        return *existing;
    }
    members_.emplace_back(std::move(key), std::move(value));
    return members_.back().second;
}

bool Object::erase(std::string_view key) {
    return std::erase_if(members_, [&](const Member& m) { return m.first == key; }) > 0;
}

bool operator==(const Object& a, const Object& b) { return a.members_ == b.members_; }

// -------------------------------------------------------------------- Value

Value::Value(Array a) : v_(std::make_shared<Array>(std::move(a))) {}
Value::Value(Object o) : v_(std::make_shared<Object>(std::move(o))) {}

std::string_view to_string(Type t) noexcept {
    switch (t) {
        case Type::kNull: return "null";
        case Type::kBool: return "boolean";
        case Type::kInteger: return "integer";
        case Type::kNumber: return "number";
        case Type::kString: return "string";
        case Type::kArray: return "array";
        case Type::kObject: return "object";
    }
    return "?";
}

Type Value::type() const noexcept { return static_cast<Type>(v_.index()); }

std::optional<bool> Value::as_bool() const noexcept {
    if (const bool* b = std::get_if<bool>(&v_)) return *b;
    return std::nullopt;
}

std::optional<std::int64_t> Value::as_integer() const noexcept {
    if (const auto* i = std::get_if<std::int64_t>(&v_)) return *i;
    if (const auto* d = std::get_if<double>(&v_)) {
        // 3.0 — тоже целое (кто-то пишет "tab_size": 4.0).
        if (std::isfinite(*d) && std::trunc(*d) == *d && std::abs(*d) < 9.0e15) return static_cast<std::int64_t>(*d);
    }
    return std::nullopt;
}

std::optional<double> Value::as_number() const noexcept {
    if (const auto* i = std::get_if<std::int64_t>(&v_)) return static_cast<double>(*i);
    if (const auto* d = std::get_if<double>(&v_)) return *d;
    return std::nullopt;
}

const std::string* Value::as_string() const noexcept { return std::get_if<std::string>(&v_); }

const Array* Value::as_array() const noexcept {
    const auto* p = std::get_if<std::shared_ptr<Array>>(&v_);
    return p ? p->get() : nullptr;
}

const Object* Value::as_object() const noexcept {
    const auto* p = std::get_if<std::shared_ptr<Object>>(&v_);
    return p ? p->get() : nullptr;
}

Array* Value::as_array() noexcept {
    auto* p = std::get_if<std::shared_ptr<Array>>(&v_);
    if (!p) return nullptr;
    if (p->use_count() > 1) *p = std::make_shared<Array>(**p);  // копирование при записи
    return p->get();
}

Object* Value::as_object() noexcept {
    auto* p = std::get_if<std::shared_ptr<Object>>(&v_);
    if (!p) return nullptr;
    if (p->use_count() > 1) *p = std::make_shared<Object>(**p);  // копирование при записи
    return p->get();
}

const Value* Value::find(std::string_view key) const noexcept {
    const Object* o = as_object();
    return o ? o->find(key) : nullptr;
}

bool operator==(const Value& a, const Value& b) {
    if (a.v_.index() != b.v_.index()) return false;
    if (const Array* x = a.as_array()) return *x == *b.as_array();
    if (const Object* x = a.as_object()) return *x == *b.as_object();
    return a.v_ == b.v_;
}

// ------------------------------------------------------------------- парсер

namespace {

class Parser {
public:
    Parser(std::string_view text, const ParseOptions& options) : s_(text), opt_(options) {}

    Result<Value> run() {
        if (s_.starts_with("\xEF\xBB\xBF")) pos_ = 3;  // необязательный UTF-8 BOM
        Value v;
        if (!skip_space() || !parse_value(v, 0) || !skip_space()) return error();
        if (pos_ != s_.size()) {
            fail("unexpected content after the value");
            return error();
        }
        return v;
    }

private:
    bool fail(std::string message) {
        if (message_.empty()) {
            message_ = std::move(message);
            error_pos_ = pos_;
        }
        return false;
    }

    Error error() const {
        // Позиция вычисляется только при ошибке: строки и колонки (в символах) с 1.
        std::size_t line = 1;
        std::size_t col = 1;
        for (std::size_t i = 0; i < error_pos_ && i < s_.size(); i += utf8::decode(s_, i).len) {
            if (s_[i] == '\n') {
                ++line;
                col = 1;
            } else {
                ++col;
            }
        }
        return Error{0, std::format("{}:{}: {}", line, col, message_)};
    }

    bool eof() const noexcept { return pos_ >= s_.size(); }
    char peek() const noexcept { return eof() ? '\0' : s_[pos_]; }

    // Пробелы и (если разрешены) комментарии.
    bool skip_space() {
        while (!eof()) {
            const char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else if (c == '/' && pos_ + 1 < s_.size() && (s_[pos_ + 1] == '/' || s_[pos_ + 1] == '*')) {
                if (!opt_.allow_comments) return fail("comments are not allowed");
                if (s_[pos_ + 1] == '/') {
                    const std::size_t nl = s_.find('\n', pos_);
                    pos_ = nl == std::string_view::npos ? s_.size() : nl;
                } else {
                    const std::size_t end = s_.find("*/", pos_ + 2);
                    if (end == std::string_view::npos) return fail("unterminated comment");
                    pos_ = end + 2;
                }
            } else {
                break;
            }
        }
        return true;
    }

    bool parse_value(Value& out, std::size_t depth) {
        if (eof()) return fail("unexpected end of input, expected a value");
        if (opt_.max_nodes != 0 && ++nodes_ > opt_.max_nodes) return fail("too many JSON values");
        switch (peek()) {
            case '{': return parse_object(out, depth);
            case '[': return parse_array(out, depth);
            case '"': {
                std::string s;
                if (!parse_string(s)) return false;
                out = Value(std::move(s));
                return true;
            }
            case 't': return parse_literal("true", Value(true), out);
            case 'f': return parse_literal("false", Value(false), out);
            case 'n': return parse_literal("null", Value(nullptr), out);
            default:
                if (peek() == '-' || (peek() >= '0' && peek() <= '9')) return parse_number(out);
                return fail(std::format("unexpected character '{}'", current_char()));
        }
    }

    // Текущий символ целиком (UTF-8), для сообщений об ошибках.
    std::string current_char() const {
        const utf8::Decoded d = utf8::decode(s_, pos_);
        if (d.len == 1) return describe(s_[pos_]);
        return std::string(s_.substr(pos_, d.len));
    }

    static std::string describe(char c) {
        if (static_cast<unsigned char>(c) < 0x20) return std::format("\\x{:02X}", static_cast<unsigned>(c));
        return std::string(1, c);
    }

    bool parse_literal(std::string_view word, Value v, Value& out) {
        if (s_.substr(pos_, word.size()) != word) return fail(std::format("invalid literal, expected '{}'", word));
        pos_ += word.size();
        out = std::move(v);
        return true;
    }

    bool parse_object(Value& out, std::size_t depth) {
        if (depth >= opt_.max_depth) return fail("nesting is too deep");
        TopLevelSpans* spans = depth == 0 ? opt_.spans : nullptr;
        if (spans) spans->open_brace = pos_;
        ++pos_;  // {
        Object obj;
        if (!skip_space()) return false;
        if (peek() == '}') {
            if (spans) spans->close_brace = pos_;
            ++pos_;
            out = Value(std::move(obj));
            return true;
        }
        for (;;) {
            if (peek() != '"') return fail("expected a string key");
            std::string key;
            if (!parse_string(key) || !skip_space()) return false;
            if (peek() != ':') return fail("expected ':' after the key");
            if (opt_.reject_duplicate_keys && obj.contains(key)) return fail("duplicate object key");
            ++pos_;
            Value v;
            if (!skip_space()) return false;
            const std::size_t value_begin = pos_;
            if (!parse_value(v, depth + 1)) return false;
            if (spans) spans->members.push_back({key, value_begin, pos_});
            if (!skip_space()) return false;
            obj.set(std::move(key), std::move(v));  // повторный ключ заменяет прежний
            if (peek() == '}') {
                if (spans) spans->close_brace = pos_;
                ++pos_;
                break;
            }
            if (peek() != ',') return fail("expected ',' or '}'");
            ++pos_;
            if (!skip_space()) return false;
            if (peek() == '}') {
                if (!opt_.allow_trailing_commas) return fail("trailing comma is not allowed");
                if (spans) spans->close_brace = pos_;
                ++pos_;
                break;
            }
        }
        out = Value(std::move(obj));
        return true;
    }

    bool parse_array(Value& out, std::size_t depth) {
        if (depth >= opt_.max_depth) return fail("nesting is too deep");
        ++pos_;  // [
        Array arr;
        if (!skip_space()) return false;
        if (peek() == ']') {
            ++pos_;
            out = Value(std::move(arr));
            return true;
        }
        for (;;) {
            Value v;
            if (!parse_value(v, depth + 1) || !skip_space()) return false;
            arr.push_back(std::move(v));
            if (peek() == ']') {
                ++pos_;
                break;
            }
            if (peek() != ',') return fail("expected ',' or ']'");
            ++pos_;
            if (!skip_space()) return false;
            if (peek() == ']') {
                if (!opt_.allow_trailing_commas) return fail("trailing comma is not allowed");
                ++pos_;
                break;
            }
        }
        out = Value(std::move(arr));
        return true;
    }

    bool parse_hex4(std::uint32_t& out) {
        if (pos_ + 4 > s_.size()) return fail("incomplete \\u escape");
        // Таблица и один разбор четырёх цифр вместо ветвления на каждый байт:
        // в IPC строка может содержать миллион escape-последовательностей.
        static constexpr auto kHex = [] {
            std::array<std::uint32_t, 256> values{};
            values.fill(256);
            for (std::size_t i = 0; i < 10; ++i) values['0' + i] = static_cast<std::uint32_t>(i);
            for (std::size_t i = 0; i < 6; ++i) {
                values['a' + i] = static_cast<std::uint32_t>(i + 10);
                values['A' + i] = static_cast<std::uint32_t>(i + 10);
            }
            return values;
        }();
        const auto a = kHex[static_cast<unsigned char>(s_[pos_])];
        const auto b = kHex[static_cast<unsigned char>(s_[pos_ + 1])];
        const auto c = kHex[static_cast<unsigned char>(s_[pos_ + 2])];
        const auto d = kHex[static_cast<unsigned char>(s_[pos_ + 3])];
        if (((a | b | c | d) & 256U) != 0) {
            // Сохраняем позицию ошибки на первой неверной цифре.
            while (kHex[static_cast<unsigned char>(s_[pos_++])] != 256) {}
            return fail("invalid hex digit in \\u escape");
        }
        pos_ += 4;
        out = (a << 12U) | (b << 8U) | (c << 4U) | d;
        return true;
    }

    bool parse_string(std::string& out) {
        ++pos_;  // "
        for (;;) {
            if (eof()) return fail("unterminated string");
            const auto c = static_cast<unsigned char>(s_[pos_]);
            if (c == '"') {
                ++pos_;
                return true;
            }
            if (c < 0x20) return fail("control character in string (use \\n, \\t, ...)");
            if (c >= 0x80) {
                const utf8::Decoded d = utf8::decode(s_, pos_);
                if (d.cp == utf8::kReplacement && d.len == 1) return fail("invalid UTF-8 in string");
                out.append(s_.substr(pos_, d.len));
                pos_ += d.len;
                continue;
            }
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                ++pos_;
                continue;
            }
            if (++pos_ >= s_.size()) return fail("unterminated escape");
            const char e = s_[pos_++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    std::uint32_t cp = 0;
                    if (!parse_hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {  // суррогатная пара
                        if (s_.substr(pos_, 2) != "\\u") return fail("unpaired surrogate in \\u escape");
                        pos_ += 2;
                        std::uint32_t lo = 0;
                        if (!parse_hex4(lo)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) return fail("invalid low surrogate in \\u escape");
                        cp = 0x10000 + ((cp - 0xD800) << 10U) + (lo - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return fail("unpaired surrogate in \\u escape");
                    }
                    if (cp < 0x80) out.push_back(static_cast<char>(cp));
                    else utf8::append(out, cp);
                    break;
                }
                default: return fail(std::format("invalid escape '\\{}'", describe(e)));
            }
        }
    }

    bool parse_number(Value& out) {
        // Строгая грамматика JSON: -?(0|[1-9]\d*)(\.\d+)?([eE][+-]?\d+)?
        const std::size_t start = pos_;
        const auto digits = [&] {
            const std::size_t from = pos_;
            while (!eof() && peek() >= '0' && peek() <= '9') ++pos_;
            return pos_ > from;
        };
        if (peek() == '-') ++pos_;
        if (peek() == '0') {
            ++pos_;
            if (!eof() && peek() >= '0' && peek() <= '9') return fail("leading zeros are not allowed");
        } else if (!digits()) {
            return fail("invalid number");
        }
        bool integral = true;
        if (peek() == '.') {
            ++pos_;
            integral = false;
            if (!digits()) return fail("expected digits after '.'");
        }
        if (peek() == 'e' || peek() == 'E') {
            ++pos_;
            integral = false;
            if (peek() == '+' || peek() == '-') ++pos_;
            if (!digits()) return fail("expected digits in exponent");
        }
        const std::string_view text = s_.substr(start, pos_ - start);
        if (integral) {
            std::int64_t i = 0;
            const auto [p, ec] = std::from_chars(text.data(), text.data() + text.size(), i);
            if (ec == std::errc{} && p == text.data() + text.size()) {
                out = Value(i);
                return true;
            }
            // Не влезло в int64 — как double.
        }
        double d = 0;
        const auto [p, ec] = std::from_chars(text.data(), text.data() + text.size(), d);
        if (ec != std::errc{} || p != text.data() + text.size()) return fail("number is out of range");
        out = Value(d);
        return true;
    }

    std::string_view s_;
    ParseOptions opt_;
    std::size_t nodes_ = 0;
    std::size_t pos_ = 0;
    std::string message_;
    std::size_t error_pos_ = 0;
};

// ------------------------------------------------------------------- запись

void write_string(std::string& out, std::string_view s) {
    out.push_back('"');
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char ch = s[i];
        const auto c = static_cast<unsigned char>(ch);
        if (c >= 0x80) {
            // Записанный JSON всегда валиден: невалидный UTF-8 (например, имя файла с
            // диска) заменяется на U+FFFD, иначе файл потом не прочитается.
            const utf8::Decoded d = utf8::decode(s, i);
            if (d.cp == utf8::kReplacement && d.len == 1) {
                out += "\\ufffd";  // escape-последовательность JSON, а не сам символ
            } else {
                out.append(s.substr(i, d.len));
            }
            i += d.len - 1;
            continue;
        }
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    // Управляющие байты часто встречаются в файловом IPC (NUL).
                    // Не запускаем общий форматтер для каждого байта большого текста.
                    static constexpr std::string_view kHex = "0123456789abcdef";
                    const std::array escape{'\\', 'u', '0', '0', kHex[c >> 4U], kHex[c & 0xFU]};
                    out.append(escape.data(), escape.size());
                } else {
                    out.push_back(ch);  // UTF-8 как есть
                }
        }
    }
    out.push_back('"');
}

void write_value(std::string& out, const Value& v, const WriteOptions& opt, int level) {
    const auto newline = [&](int lvl) {
        if (opt.indent <= 0) return;
        out.push_back('\n');
        out.append(static_cast<std::size_t>(opt.indent) * static_cast<std::size_t>(lvl), ' ');
    };
    switch (v.type()) {
        case Type::kNull: out += "null"; break;
        // value_or: тип уже проверен switch'ем, значения по умолчанию недостижимы.
        case Type::kBool: out += v.as_bool().value_or(false) ? "true" : "false"; break;
        case Type::kInteger: out += std::to_string(v.as_integer().value_or(0)); break;
        case Type::kNumber: {
            const double d = v.as_number().value_or(0.0);
            if (!std::isfinite(d)) {
                out += "null";  // NaN/Inf в JSON невыразимы
                break;
            }
            char buf[32];
            const auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), d);  // кратчайшее точное представление
            const std::string_view text(buf, static_cast<std::size_t>(end - buf));
            out += text;
            // 2.0 пишется как "2.0", иначе при чтении превратится в целое.
            if (text.find_first_of(".eEn") == std::string_view::npos) out += ".0";
            break;
        }
        case Type::kString: write_string(out, *v.as_string()); break;
        case Type::kArray: {
            const Array& a = *v.as_array();
            if (a.empty()) {
                out += "[]";
                break;
            }
            out.push_back('[');
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (i > 0) out.push_back(',');
                newline(level + 1);
                write_value(out, a[i], opt, level + 1);
            }
            newline(level);
            out.push_back(']');
            break;
        }
        case Type::kObject: {
            const Object& o = *v.as_object();
            if (o.empty()) {
                out += "{}";
                break;
            }
            out.push_back('{');
            bool first = true;
            for (const auto& [key, value] : o) {
                if (!first) out.push_back(',');
                first = false;
                newline(level + 1);
                write_string(out, key);
                out += opt.indent > 0 ? ": " : ":";
                write_value(out, value, opt, level + 1);
            }
            newline(level);
            out.push_back('}');
            break;
        }
    }
}

}  // namespace

Result<Value> parse(std::string_view text, const ParseOptions& options) { return Parser(text, options).run(); }

std::string write(const Value& value, const WriteOptions& options) {
    std::string out;
    write_value(out, value, options, 0);
    return out;
}

}  // namespace b3ed::json
