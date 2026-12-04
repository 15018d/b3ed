// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <random>
#include <string>
#include <string_view>

#include "core/json.hpp"
#include "core/utf8.hpp"

using namespace b3ed;
using json::Value;

TEST_CASE("json: optional node budgets count values before allocation") {
    CHECK(json::parse(R"({"items":[1,2]})", {.max_nodes = 4}));
    CHECK_FALSE(json::parse(R"({"items":[1,2]})", {.max_nodes = 3}));
    CHECK(json::parse("null", {.max_nodes = 1}));
    CHECK(json::parse("[]", {.max_nodes = 1}));
    CHECK_FALSE(json::parse("[null]", {.max_nodes = 1}));
    CHECK_FALSE(json::parse(R"({"same":1,"same":2})", {.max_nodes = 2}));
    CHECK(json::parse("[1,2,3]", {.max_nodes = 0}));
}

TEST_CASE("json: strict duplicate rejection is independent from JSONC defaults") {
    CHECK(json::parse(R"({"same":1,"same":2})"));
    CHECK_FALSE(json::parse(R"({"same":1,"same":2})", {.reject_duplicate_keys = true}));
    CHECK_FALSE(json::parse(R"({"same":1,"\u0073ame":2})", {.reject_duplicate_keys = true}));
    CHECK(json::parse(R"({"left":{"same":1},"right":{"same":2}})", {.reject_duplicate_keys = true}));
}

namespace {

Value parse_ok(std::string_view text) {
    auto r = json::parse(text);
    REQUIRE_MESSAGE(r, (r ? std::string() : r.error().message));
    return *r;
}

std::string parse_error(std::string_view text, const json::ParseOptions& opt = {}) {
    auto r = json::parse(text, opt);
    REQUIRE_FALSE(r);
    return r.error().message;
}

}  // namespace

TEST_CASE("json: scalars and containers") {
    CHECK(parse_ok("null").is_null());
    CHECK(parse_ok("true").as_bool() == true);
    CHECK(parse_ok(" false ").as_bool() == false);
    CHECK(parse_ok("42").as_integer() == 42);
    CHECK(parse_ok("-0").as_integer() == 0);
    CHECK(parse_ok("9223372036854775807").as_integer() == INT64_MAX);
    CHECK(parse_ok("9223372036854775808").is_number());  // не влезло в int64 — double
    CHECK(parse_ok("1.5e3").as_number() == 1500.0);
    CHECK(parse_ok("4.0").as_integer() == 4);  // целое, записанное дробью
    CHECK_FALSE(parse_ok("4.5").as_integer());
    CHECK(*parse_ok(R"("a\"b\\c\/\n\t")").as_string() == "a\"b\\c/\n\t");

    const Value v = parse_ok(R"({"name": "b3ed", "tabs": [1, 2.5, "x", null], "nested": {"ok": true}})");
    REQUIRE(v.is_object());
    CHECK(*v.find("name")->as_string() == "b3ed");
    const json::Array& tabs = *v.find("tabs")->as_array();
    REQUIRE(tabs.size() == 4);
    CHECK(tabs[1].as_number() == 2.5);
    CHECK(tabs[3].is_null());
    CHECK(v.find("nested")->find("ok")->as_bool() == true);
    CHECK(v.find("missing") == nullptr);
    CHECK(parse_ok("[]").as_array()->empty());
    CHECK(parse_ok("{}").as_object()->empty());
}

TEST_CASE("json: unicode") {
    CHECK(*parse_ok(R"("\u044f\u00e9")").as_string() == "яé");
    CHECK(*parse_ok(R"("\ud83d\ude00")").as_string() == "😀");  // суррогатная пара
    CHECK(*parse_ok("\"прямо в UTF-8 😀\"").as_string() == "прямо в UTF-8 😀");
    CHECK(parse_ok("\xEF\xBB\xBF{}").is_object());  // BOM в начале файла
    CHECK(parse_error(R"("\ud83d")").find("unpaired surrogate") != std::string::npos);
    CHECK(parse_error(R"("\ude00")").find("unpaired surrogate") != std::string::npos);
    CHECK(parse_error("\"bad \xFF utf8\"").find("invalid UTF-8") != std::string::npos);
}

TEST_CASE("json: four-digit escapes preserve every non-surrogate BMP code point") {
    std::string encoded = "\"";
    std::string expected;
    constexpr std::string_view kHex = "0123456789aBcDeF";
    for (std::uint32_t cp = 0; cp <= 0xFFFF; ++cp) {
        if (cp >= 0xD800 && cp <= 0xDFFF) continue;
        encoded += "\\u";
        for (const auto shift : {12U, 8U, 4U, 0U}) encoded += kHex[(cp >> shift) & 0xFU];
        utf8::append(expected, cp);
    }
    encoded += '"';
    const auto parsed = json::parse(encoded);
    REQUIRE(parsed);
    REQUIRE(parsed->as_string());
    CHECK(*parsed->as_string() == expected);
    CHECK(parse_ok(json::write(*parsed, {.indent = 0})) == *parsed);
}

TEST_CASE("json: four-digit escapes reject invalid bytes at every digit position") {
    for (unsigned byte = 0; byte <= 255; ++byte) {
        if ((byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f') || (byte >= 'A' && byte <= 'F')) continue;
        for (std::size_t digit = 0; digit < 4; ++digit) {
            CAPTURE(byte);
            CAPTURE(digit);
            std::string encoded = R"("\u0000")";
            encoded[3 + digit] = static_cast<char>(byte);
            const auto position = byte == '\n' ? "2:1" : "1:" + std::to_string(5 + digit);
            CHECK(parse_error(encoded) == position + ": invalid hex digit in \\u escape");
        }
    }
    for (const auto* encoded : {R"("\u)", R"("\u0)", R"("\u00)", R"("\u000)"})
        CHECK(parse_error(encoded).find("incomplete \\u escape") != std::string::npos);
}

TEST_CASE("json: JSONC — comments and trailing commas") {
    const Value v = parse_ok(R"(
        // настройки редактора
        {
            "font_size": 15, // в пикселях
            /* многострочный
               комментарий */
            "rulers": [80, 120,],
        }
    )");
    CHECK(v.find("font_size")->as_integer() == 15);
    CHECK(v.find("rulers")->as_array()->size() == 2);

    const json::ParseOptions strict{.allow_comments = false, .allow_trailing_commas = false};
    CHECK(parse_error("// x\n1", strict).find("comments are not allowed") != std::string::npos);
    CHECK(parse_error("[1,]", strict).find("trailing comma") != std::string::npos);
    CHECK(parse_error("{\"a\":1,}", strict).find("trailing comma") != std::string::npos);
    CHECK(parse_error("/* open").find("unterminated comment") != std::string::npos);
}

TEST_CASE("json: errors carry line and column") {
    CHECK(parse_error("{\n  \"a\": 1\n  \"b\": 2\n}") == "3:3: expected ',' or '}'");
    CHECK(parse_error("[1, 2") == "1:6: expected ',' or ']'");
    CHECK(parse_error("") == "1:1: unexpected end of input, expected a value");
    CHECK(parse_error("{\"ключ\": тру}") == "1:10: unexpected character 'т'");  // колонки — в символах
    CHECK(parse_error("01").find("leading zeros") != std::string::npos);
    CHECK(parse_error("1.").find("digits after '.'") != std::string::npos);
    CHECK(parse_error("1e").find("exponent") != std::string::npos);
    CHECK(parse_error("tru").find("expected 'true'") != std::string::npos);
    CHECK(parse_error("{1: 2}").find("expected a string key") != std::string::npos);
    CHECK(parse_error("\"a\nb\"").find("control character") != std::string::npos);
    CHECK(parse_error("\"\\q\"").find("invalid escape") != std::string::npos);
    CHECK(parse_error("1 2").find("unexpected content") != std::string::npos);
    CHECK(parse_error("\"open").find("unterminated string") != std::string::npos);
}

TEST_CASE("json: nesting limit protects the stack") {
    const std::string deep(100000, '[');
    CHECK(parse_error(deep).find("nesting is too deep") != std::string::npos);
    CHECK(parse_ok(std::string(200, '[') + std::string(200, ']')).is_array());
}

TEST_CASE("json: duplicate keys replace in place, order is preserved") {
    const Value v = parse_ok(R"({"b": 1, "a": 2, "b": 3})");
    const json::Object& o = *v.as_object();
    REQUIRE(o.size() == 2);
    CHECK(o.begin()->first == "b");
    CHECK(o.begin()->second.as_integer() == 3);
    CHECK(json::write(v, {.indent = 0}) == R"({"b":3,"a":2})");
}

TEST_CASE("json: write and roundtrip") {
    json::Object o;
    o.set("int", 7);
    o.set("double", 2.0);
    o.set("big", 1e300);
    o.set("text", "кавычки \" и \\ и \n и \x01");
    std::string controls;
    for (char value = 0; value < 32; ++value) controls.push_back(value);
    o.set("controls", controls);
    o.set("list", json::Array{true, nullptr, json::Array{}, json::Object{}});
    const Value v(std::move(o));

    const std::string pretty = json::write(v);
    CHECK(pretty.find("\n    \"int\": 7,") != std::string::npos);
    CHECK(pretty.find("\"double\": 2.0") != std::string::npos);  // дробное остаётся дробным
    CHECK(pretty.find("\\u0001") != std::string::npos);
    CHECK(parse_ok(pretty) == v);
    CHECK(parse_ok(json::write(v, {.indent = 0})) == v);
    CHECK(json::write(Value(std::nan(""))) == "null");
}

TEST_CASE("json: writing invalid UTF-8 still produces valid JSON") {
    const Value v(std::string("file_\xFF\xFE.txt"));
    const std::string text = json::write(v);
    CHECK(text == R"("file_\ufffd\ufffd.txt")");
    CHECK(*parse_ok(text).as_string() == "file_\xEF\xBF\xBD\xEF\xBF\xBD.txt");
}

TEST_CASE("json: copies have value semantics (copy-on-write)") {
    Value a = parse_ok(R"({"list": [1, 2]})");
    const Value b = a;  // разделяет данные
    a.as_object()->set("new", 1);
    const Value three(3);  // именованное: GCC -O2 ложно предупреждает о временном variant
    a.as_object()->find("list")->as_array()->push_back(three);
    CHECK(b.find("new") == nullptr);  // оригинал не изменился
    CHECK(b.find("list")->as_array()->size() == 2);
    CHECK(a.find("list")->as_array()->size() == 3);
    CHECK(a.as_object()->erase("new"));
    CHECK_FALSE(a.as_object()->erase("new"));
}

TEST_CASE("json: random documents roundtrip") {
    std::mt19937 rng(3);
    const auto random_value = [&](auto&& self, int depth) -> Value {
        switch (depth > 3 ? rng() % 5 : rng() % 7) {
            case 0: return Value(nullptr);
            case 1: return Value(rng() % 2 == 0);
            case 2: return Value(static_cast<std::int64_t>(rng()) - 2'000'000'000);
            case 3: return Value(static_cast<double>(rng()) / 7.0);
            case 4: {
                std::string s;
                // Целые символы (индексация байтов UTF-8 литерала порезала бы их пополам).
                const char* chars[] = {"a", "Я", "\"", "\\", "\n", "\t", "😀", "/", "\x01"};
                for (int i = 0; i < static_cast<int>(rng() % 8); ++i) s += chars[rng() % std::size(chars)];
                return Value(s);
            }
            case 5: {
                json::Array a;
                for (int i = 0; i < static_cast<int>(rng() % 5); ++i) a.push_back(self(self, depth + 1));
                return Value(std::move(a));
            }
            default: {
                json::Object o;
                for (int i = 0; i < static_cast<int>(rng() % 5); ++i) o.set("k" + std::to_string(rng() % 10), self(self, depth + 1));
                return Value(std::move(o));
            }
        }
    };
    for (int i = 0; i < 300; ++i) {
        const Value v = random_value(random_value, 0);
        CHECK(parse_ok(json::write(v)) == v);
        CHECK(parse_ok(json::write(v, {.indent = 0})) == v);
    }
}
