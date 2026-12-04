// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Корень тестовых данных задаёт CMake; __FILE__ может быть переписан ccache.
#include "platform/fs.hpp"

namespace b3ed::test {
inline std::filesystem::path source_path(std::string_view relative = {}) {
    return fs::from_utf8(B3ED_TEST_SOURCE_DIR) / fs::from_utf8(relative);
}
}  // namespace b3ed::test
