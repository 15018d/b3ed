// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// JSON для конфигурации (настройки, кеймапы, темы, манифесты плагинов).
//
// Парсер понимает JSONC — то, что люди пишут в конфигах Sublime Text / VS Code:
// комментарии // и /* */, висячие запятые. Ошибки — с позицией «строка:колонка».
//
// Свойства значений:
//  * порядок ключей объекта сохраняется (сериализация не перемешивает файл);
//  * повторный ключ заменяет прежнее значение (как в Sublime);
//  * целые числа хранятся точно (int64), дробные — double.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "core/result.hpp"

namespace b3ed::json {

class Value;
// vector неполного типа допустим (C++17); pair — нет, поэтому Object объявлен после Value.
using Array = std::vector<Value>;

class Object;

enum class Type : std::uint8_t { kNull, kBool, kInteger, kNumber, kString, kArray, kObject };

std::string_view to_string(Type t) noexcept;

class Value {
public:
    Value() noexcept = default;  // null
    Value(std::nullptr_t /*null*/) noexcept {}
    Value(bool b) noexcept : v_(b) {}
    Value(int i) noexcept : v_(std::int64_t{i}) {}
    Value(std::int64_t i) noexcept : v_(i) {}
    Value(double d) noexcept : v_(d) {}
    Value(const char* s) : v_(std::string(s)) {}
    Value(std::string_view s) : v_(std::string(s)) {}
    Value(std::string s) noexcept : v_(std::move(s)) {}
    Value(Array a);   // определены в .cpp: здесь Object ещё неполный тип
    Value(Object o);

    Type type() const noexcept;
    bool is_null() const noexcept { return type() == Type::kNull; }
    bool is_bool() const noexcept { return type() == Type::kBool; }
    bool is_integer() const noexcept { return type() == Type::kInteger; }
    bool is_number() const noexcept { return type() == Type::kInteger || type() == Type::kNumber; }
    bool is_string() const noexcept { return type() == Type::kString; }
    bool is_array() const noexcept { return type() == Type::kArray; }
    bool is_object() const noexcept { return type() == Type::kObject; }

    // Доступ с проверкой типа (nullopt / nullptr при несовпадении).
    std::optional<bool> as_bool() const noexcept;
    std::optional<std::int64_t> as_integer() const noexcept;  // и из целочисленного double
    std::optional<double> as_number() const noexcept;
    const std::string* as_string() const noexcept;
    const Array* as_array() const noexcept;
    const Object* as_object() const noexcept;
    Array* as_array() noexcept;
    Object* as_object() noexcept;

    // Поиск по ключу в объекте (nullptr, если это не объект или ключа нет).
    const Value* find(std::string_view key) const noexcept;

    friend bool operator==(const Value& a, const Value& b);

private:
    // Массивы и объекты — через shared_ptr с копированием при записи: Value маленький,
    // копия большого дерева конфигурации дешёвая, а семантика — значений: неконстантные
    // as_array()/as_object() сначала отсоединяют общие данные (детач при use_count > 1),
    // поэтому изменение копии никогда не меняет оригинал.
    std::variant<std::nullptr_t, bool, std::int64_t, double, std::string, std::shared_ptr<Array>,
                 std::shared_ptr<Object>>
        v_{nullptr};
};

// Объект с сохранением порядка ключей. Поиск линейный: в конфигах объекты небольшие.
class Object {
public:
    using Member = std::pair<std::string, Value>;

    const Value* find(std::string_view key) const noexcept;
    Value* find(std::string_view key) noexcept;
    bool contains(std::string_view key) const noexcept { return find(key) != nullptr; }
    // Вставить или заменить (замена сохраняет позицию ключа).
    Value& set(std::string key, Value value);
    bool erase(std::string_view key);

    std::size_t size() const noexcept { return members_.size(); }
    bool empty() const noexcept { return members_.empty(); }
    auto begin() const noexcept { return members_.begin(); }
    auto end() const noexcept { return members_.end(); }

    friend bool operator==(const Object& a, const Object& b);

private:
    std::vector<Member> members_;
};

// Позиции верхнего уровня (если документ — объект): для точечной правки файла с
// сохранением комментариев и форматирования (запись настройки в settings.json).
struct TopLevelSpans {
    struct Member {
        std::string key;
        std::size_t value_begin = 0;  // байтовый диапазон значения [begin, end)
        std::size_t value_end = 0;
    };
    std::vector<Member> members;
    std::size_t open_brace = std::string_view::npos;
    std::size_t close_brace = std::string_view::npos;
};

struct ParseOptions {
    bool allow_comments = true;
    bool allow_trailing_commas = true;
    std::size_t max_depth = 256;  // защита от переполнения стека на вредоносном вводе
    TopLevelSpans* spans = nullptr;  // заполнить позиции верхнего уровня
    std::size_t max_nodes = 0;  // ноль — без лимита; ключи объектов узлами не считаются
    bool reject_duplicate_keys = false;
};

// Ошибка разбора: Error::message — "строка:колонка: описание" (с 1).
Result<Value> parse(std::string_view text, const ParseOptions& options = {});

struct WriteOptions {
    int indent = 4;  // 0 — в одну строку
};
std::string write(const Value& value, const WriteOptions& options = {});

}  // namespace b3ed::json
