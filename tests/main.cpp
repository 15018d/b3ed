// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include "core/log.hpp"
#include "plugins/runtime.hpp"
#include "plugins/file_io.hpp"
#include "plugins/http_io.hpp"
#include "platform/owned_process.hpp"

// Тесты по умолчанию молчат (уровень warn), чтобы вывод показывал только проблемы.
// Подробности при отладке: B3ED_LOG=debug ./b3ed_tests -tc="..."
int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--plugin-http") return b3ed::plugins::run_http_helper();
    if (argc >= 3 && std::string_view(argv[1]) == "--process-launcher") return b3ed::platform::run_process_launcher(argc, argv);
    if (argc == 2 && std::string_view(argv[1]) == "--plugin-host") return b3ed::plugins::run_host();
    if (argc == 4 && std::string_view(argv[1]) == "--plugin-read-text") return b3ed::plugins::run_file_reader(argv[2], argv[3]);
    b3ed::log::set_level(b3ed::log::Level::Warn);
    b3ed::log::apply_level_from_env();
    doctest::Context context(argc, argv);
    return context.run();
}
