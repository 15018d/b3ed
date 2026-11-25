// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Разделители комментария — данные языка, без зависимости от документа и UI.
#include <string>
namespace b3ed {
struct BlockComment {
    std::string opening;
    std::string closing;
    friend bool operator==(const BlockComment&, const BlockComment&) = default;
};
}  // namespace b3ed
