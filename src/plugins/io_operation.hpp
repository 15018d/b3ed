// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Одна ожидаемая операция задачи. Планировщику не нужны детали её транспорта;
// конкретный владелец сохраняет собственные правила отмены, квоты и таймаута.
#include <chrono>
#include "core/json.hpp"

namespace b3ed::plugins {
class IoOperation {
public:
    using Clock = std::chrono::steady_clock;
    IoOperation() = default;
    virtual ~IoOperation() = default;
    IoOperation(const IoOperation&) = delete;
    IoOperation& operator=(const IoOperation&) = delete;
    IoOperation(IoOperation&&) = delete;
    IoOperation& operator=(IoOperation&&) = delete;
    virtual bool ready() const = 0;
    virtual Clock::time_point deadline() const = 0;
    virtual json::Value take() = 0;
};
}  // namespace b3ed::plugins
