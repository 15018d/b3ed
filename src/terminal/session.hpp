// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Сессия оболочки: запуск, I/O и VT — в фоне; UI читает неизменяемый Snapshot.
// Очередь ввода ограничена; закрытие — запрос без ожидания на UI-потоке.
#include <functional>
#include <memory>

#include "platform/pty.hpp"
#include "terminal/model.hpp"
namespace b3ed::terminal {
enum class State { Starting, Running, Exited, Failed };
struct Snapshot {
    State state = State::Starting;
    int exit_code = 0;
    std::string error;
    std::shared_ptr<const Frame> frame;
};
class Session {
public:
    Session(platform::ProcessOptions options, int rows, int columns, std::size_t scrollback,
            std::function<void()> wake);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;
    bool text(std::string_view text);
    bool paste(std::string_view text);
    bool key(const Input& key);
    void resize(int rows, int columns);
    void clear_history();
    void set_palette(const Palette& palette);
    void close();
    bool finished() const;
    std::shared_ptr<const Snapshot> snapshot();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace b3ed::terminal
