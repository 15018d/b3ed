// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include "core/log.hpp"
#include "plugins/runtime.hpp"

// Тесты по умолчанию молчат (уровень warn), чтобы вывод показывал только проблемы.
// Подробности при отладке: B3ED_LOG=debug ./b3ed_tests -tc="..."
int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--plugin-host") return b3ed::plugins::run_host();
    b3ed::log::set_level(b3ed::log::Level::Warn);
    b3ed::log::apply_level_from_env();
    doctest::Context context(argc, argv);
    return context.run();
}
