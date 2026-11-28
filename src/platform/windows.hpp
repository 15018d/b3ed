// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Внутренние Win32-помощники: владение HANDLE, Unicode и запуск в Job Object.
#include <windows.h>

#include <filesystem>
#include <span>
#include <stop_token>

#include "platform/process.hpp"

namespace b3ed::platform::win {
class Handle {
public:
    Handle() = default;
    explicit Handle(HANDLE value) : value_(value) {}
    ~Handle() { reset(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value_(other.release()) {}
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) reset(other.release());
        return *this;
    }
    HANDLE get() const { return value_; }
    explicit operator bool() const { return value_ && value_ != INVALID_HANDLE_VALUE; }
    HANDLE release() { return std::exchange(value_, nullptr); }
    void reset(HANDLE value = nullptr) {
        if (*this) CloseHandle(value_);
        value_ = value;
    }

private:
    HANDLE value_ = nullptr;
};
Error error(std::string_view what, DWORD code = GetLastError());
Result<std::wstring> wide(std::string_view text);
std::string utf8(std::wstring_view text);
std::optional<std::filesystem::path> environment_path(const wchar_t* name);
std::wstring quote_argument(std::wstring_view argument);
struct Child {
    Handle process;
    Handle job;
    Handle input;
    Handle output;
    Handle errors;
};
Result<Child> spawn(const ProcessOptions& options, HPCON console = nullptr);
Status write_pipe(HANDLE pipe, std::string_view bytes);
}  // namespace b3ed::platform::win
