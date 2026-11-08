// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Result<T> — значение или ошибка (аналог std::expected из C++23).
// Используется для операций, которые штатно могут провалиться: I/O, парсинг, процессы.
//
//   Result<std::string> read_file(path);
//   auto r = read_file(p);
//   if (!r) B3ED_WARN("{}", r.error().message);

#include <string>
#include <utility>
#include <variant>

#include "core/assert.hpp"

namespace b3ed {

struct Error {
    int code = 0;  // errno / GetLastError / собственный код; 0 = «без кода»
    std::string message;
};

template <class T, class E = Error>
class [[nodiscard]] Result {
public:
    Result(T value) : v_(std::in_place_index<0>, std::move(value)) {}
    Result(E error) : v_(std::in_place_index<1>, std::move(error)) {}

    bool has_value() const noexcept { return v_.index() == 0; }
    explicit operator bool() const noexcept { return has_value(); }

    T& value() & { B3ED_VERIFY(has_value()); return std::get<0>(v_); }
    const T& value() const& { B3ED_VERIFY(has_value()); return std::get<0>(v_); }
    T&& value() && { B3ED_VERIFY(has_value()); return std::get<0>(std::move(v_)); }

    T& operator*() & { return value(); }
    const T& operator*() const& { return value(); }
    T* operator->() { return &value(); }
    const T* operator->() const { return &value(); }

    const E& error() const& { B3ED_VERIFY(!has_value()); return std::get<1>(v_); }

    template <class U>
    T value_or(U&& fallback) const& {
        return has_value() ? std::get<0>(v_) : static_cast<T>(std::forward<U>(fallback));
    }

private:
    std::variant<T, E> v_;
};

// Result без значения: успех или ошибка.
template <class E>
class [[nodiscard]] Result<void, E> {
public:
    Result() = default;
    Result(E error) : err_(std::move(error)), ok_(false) {}

    bool has_value() const noexcept { return ok_; }
    explicit operator bool() const noexcept { return ok_; }
    const E& error() const& { B3ED_VERIFY(!ok_); return err_; }

private:
    E err_{};
    bool ok_ = true;
};

using Status = Result<void>;

}  // namespace b3ed
