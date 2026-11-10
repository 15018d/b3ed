// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// PTY: запускается и обслуживается только фоновыми потоками. Один читатель,
// один писатель/управляющий; read и write допускают одновременный вызов.
// Linux — forkpty, Windows — ConPTY. После terminate читатель дочитывает EOF.

#include <memory>
#include <span>
#include <stop_token>

#include "platform/process.hpp"

namespace b3ed::platform {
class Pty {
public:
    static Result<std::unique_ptr<Pty>> start(const ProcessOptions& options, int rows, int columns);
    Pty(const Pty&) = delete;
    Pty& operator=(const Pty&) = delete;
    Pty(Pty&&) = delete;
    Pty& operator=(Pty&&) = delete;
    ~Pty();
    Result<std::size_t> read(std::span<char> buffer, const std::stop_token& stop);
    Status write(std::string_view bytes, const std::stop_token& stop);
    Status resize(int rows, int columns);
    void terminate();
    int wait();
    struct Impl;

private:
    explicit Pty(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
// Профиль по умолчанию определяется платформой, не проектными настройками.
ProcessOptions default_terminal_options(const std::filesystem::path& cwd);
}  // namespace b3ed::platform
