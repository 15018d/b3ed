// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>
#include <cstdio>

#include "core/log.hpp"
#include "plugins/runtime.hpp"
#include "plugins/file_io.hpp"
#include "plugins/http_io.hpp"
#include "platform/owned_process.hpp"
#include "platform/fs.hpp"

// Тесты по умолчанию молчат (уровень warn), чтобы вывод показывал только проблемы.
// Подробности при отладке: B3ED_LOG=debug ./b3ed_tests -tc="..."
#ifdef _WIN32
#include "platform/windows.hpp"
#include <fcntl.h>
#include <io.h>
int run_windows_test_child(int argc, char** argv);
int run_windows_fake_reader(const char* path, const char* limit);
#endif
int b3ed_test_main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--checked-write-relative") {
        const auto created = b3ed::fs::write_file_checked("relative.txt", "created", {}, {});
        if (created.error) { std::fputs(created.error->message.c_str(), stderr); return 1; }
        const auto replaced = b3ed::fs::write_file_checked("relative.txt", "replaced", "created", {});
        if (replaced.error) { std::fputs(replaced.error->message.c_str(), stderr); return 2; }
        return created.published && replaced.published ? 0 : 3;
    }
#ifdef _WIN32
    if (argc >= 3 && std::string_view(argv[1]) == "--windows-child") return run_windows_test_child(argc, argv);
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--plugin-http") return b3ed::plugins::run_http_helper();
    if (argc >= 3 && std::string_view(argv[1]) == "--process-launcher") return b3ed::platform::run_process_launcher(argc, argv);
    if (argc == 2 && std::string_view(argv[1]) == "--plugin-host") return b3ed::plugins::run_host();
    if (argc == 4 && std::string_view(argv[1]) == "--plugin-read-text") {
#ifdef _WIN32
        const auto executable = b3ed::fs::executable_path();
        if (executable && executable->filename() == "b3ed-test-reader.exe") return run_windows_fake_reader(argv[2], argv[3]);
#endif
        return b3ed::plugins::run_file_reader(argv[2], argv[3]);
    }
    b3ed::log::set_level(b3ed::log::Level::Warn);
    b3ed::log::apply_level_from_env();
    doctest::Context context(argc, argv);
    return context.run();
}

#ifdef _WIN32
// NOLINTNEXTLINE(misc-use-internal-linkage,misc-const-correctness): точка входа CRT
int wmain(int argc, wchar_t** argv) {
    _setmode(_fileno(stdin), _O_BINARY); _setmode(_fileno(stdout), _O_BINARY); _setmode(_fileno(stderr), _O_BINARY);
    std::vector<std::string> strings;
    strings.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) strings.push_back(b3ed::platform::win::utf8(argv[i]));
    std::vector<char*> arguments;
    arguments.reserve(static_cast<std::size_t>(argc) + 1);
    for (auto& value : strings) arguments.push_back(value.data());
    arguments.push_back(nullptr);
    return b3ed_test_main(argc, arguments.data());
}
#else
int main(int argc, char** argv) { return b3ed_test_main(argc, argv); }
#endif
