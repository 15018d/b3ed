// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Данные запроса общие для поиска, UI и истории сессии; без зависимости от документа.
#include <string>
namespace b3ed {
struct FindQuery {
    std::string pattern;
    bool regex = false;
    bool case_sensitive = false;
    bool whole_word = false;
    friend bool operator==(const FindQuery&, const FindQuery&) = default;
};
}  // namespace b3ed
