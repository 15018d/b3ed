// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Lua VM находится только внутри дочернего хоста; наружу выходят JSON-результаты.
#include <memory>
#include "plugins/manifest.hpp"

namespace b3ed::plugins {
class Runtime {
public:
    explicit Runtime(Manifest manifest);
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;
    Runtime(Runtime&&) = delete;
    Runtime& operator=(Runtime&&) = delete;
    json::Value call(const json::Value& request);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
int run_host();
}  // namespace b3ed::plugins
