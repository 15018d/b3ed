// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Отпечаток исходных байтов: загрузка и сохранение используют уже читаемые куски.
#include <memory>
#include <string>
#include <string_view>

#include "core/result.hpp"

namespace b3ed::fs {
class ContentDigest {
public:
    static Result<ContentDigest> create();
    ContentDigest(ContentDigest&&) noexcept;
    ContentDigest& operator=(ContentDigest&&) noexcept;
    ContentDigest(const ContentDigest&) = delete;
    ContentDigest& operator=(const ContentDigest&) = delete;
    ~ContentDigest();
    Status update(std::string_view bytes);
    Result<std::string> finish();

private:
    struct Impl;
    explicit ContentDigest(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
Result<std::string> content_digest(std::string_view bytes);
bool valid_content_digest(std::string_view digest);
}  // namespace b3ed::fs
