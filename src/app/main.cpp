// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <span>
#include <string_view>

#include "config/settings.hpp"
#include "core/log.hpp"
#include "platform/fs.hpp"
#include "platform/owned_process.hpp"
#include "plugins/file_io.hpp"
#include "plugins/http_io.hpp"
#include "plugins/runtime.hpp"
#ifdef _WIN32
#include "platform/windows.hpp"
#include <fcntl.h>
#include <io.h>
#endif

#ifdef B3ED_HAS_GUI
#include "app/gui_app.hpp"
#include "ui/keymap.hpp"
#endif

namespace {

constexpr std::string_view kUsage =
    "usage: b3ed [file...] [options]\n"
    "  --font <name|path>     font family[:bold|italic] or font file\n"
    "  --font-size <px>       font size in logical pixels (default 15)\n"
    "  --text-contrast <k>    thicken light text on dark themes, 0..1 (default 0.35)\n"
    "  --settings <file>      user settings file (default: <config dir>/b3ed/settings.json)\n"
    "  --print-default-settings  print all settings with descriptions and defaults\n"
    "  --print-default-keybindings  print the built-in key bindings (keybindings.json format)\n"
    "  --no-session           don't restore the previous session and don't remember this one\n"
    "  --screenshot <file>    render one frame to PNG and exit (implies --no-session)\n"
    "  --scroll <lines>       initial scroll position (with --screenshot)\n"
    "  --exec <command>       run a command before the first frame (repeatable): a name,\n"
    "                         a name with JSON args ('editor.insert {\"text\":\"x\"}') or type:text\n"
    "  --version              print version\n"
    "\n"
    "environment: B3ED_LOG=trace|debug|info|warn|error  log level\n";


void print(std::FILE* f, std::string_view s) { std::fwrite(s.data(), 1, s.size(), f); }

[[maybe_unused]] bool parse_float(std::string_view s, float& out) {
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && ptr == s.data() + s.size() && std::isfinite(out);
}

int b3ed_main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--plugin-http") return b3ed::plugins::run_http_helper();
    if (argc >= 3 && std::string_view(argv[1]) == "--process-launcher") return b3ed::platform::run_process_launcher(argc, argv);
    if (argc == 2 && std::string_view(argv[1]) == "--plugin-host") return b3ed::plugins::run_host();
    if (argc == 4 && std::string_view(argv[1]) == "--plugin-read-text") return b3ed::plugins::run_file_reader(argv[2], argv[3]);
    b3ed::log::apply_level_from_env();
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
#ifdef B3ED_HAS_GUI
    b3ed::app::GuiOptions options;
#endif
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view a = args[i];
        if (a == "--version") {
            std::fputs("b3ed " B3ED_VERSION "\n", stdout);
            return 0;
        }
        if (a == "--print-default-settings") {
            print(stdout, b3ed::config::builtin_schema().default_settings_text());
            return 0;
        }
#ifdef B3ED_HAS_GUI
        if (a == "--print-default-keybindings") {
            print(stdout, b3ed::ui::default_keybindings_text());
            return 0;
        }
#endif
        if (a == "--help" || a == "-h") {
            print(stdout, kUsage);
            return 0;
        }
#ifdef B3ED_HAS_GUI
        const bool has_value = i + 1 < args.size();
        if (a == "--font" && has_value) {
            options.font = args[++i];
        } else if (a == "--font-size" && has_value) {
            float v = 0;
            if (!parse_float(args[++i], v)) {
                std::fputs("b3ed: invalid --font-size\n", stderr);
                return 2;
            }
            options.font_size = v;  // диапазон проверит схема настроек
        } else if (a == "--text-contrast" && has_value) {
            float v = 0;
            if (!parse_float(args[++i], v)) {
                std::fputs("b3ed: invalid --text-contrast\n", stderr);
                return 2;
            }
            options.text_contrast = v;
        } else if (a == "--settings" && has_value) {
            options.settings_file = b3ed::fs::from_utf8(args[++i]);
        } else if (a == "--no-session") {
            options.no_session = true;
        } else if (a == "--screenshot" && has_value) {
            options.screenshot = b3ed::fs::from_utf8(args[++i]);
        } else if (a == "--scroll" && has_value) {
            if (!parse_float(args[++i], options.scroll_lines)) {
                std::fputs("b3ed: invalid --scroll\n", stderr);
                return 2;
            }
        } else if (a == "--exec" && has_value) {
            options.exec.emplace_back(args[++i]);
        } else if (!a.starts_with("--")) {
            const auto path = b3ed::fs::from_utf8(a);
#if !B3ED_WITH_TOOLS
            std::error_code ec;
            if (std::filesystem::is_directory(path, ec)) {
                std::fputs("b3ed: expected a text file, got a directory\n", stderr);
                return 2;
            }
#endif
            options.files.push_back(path);
        } else {
            std::fputs("b3ed: unknown option\n", stderr);
            print(stderr, kUsage);
            return 2;
        }
#endif
    }
#ifdef B3ED_HAS_GUI
    return b3ed::app::run_gui(options);
#else
    std::fputs("b3ed was built without GUI (B3ED_BUILD_GUI=OFF)\n", stderr);
    return 1;
#endif
}

}  // namespace

#ifdef _WIN32
// NOLINTNEXTLINE(misc-use-internal-linkage,misc-const-correctness): точка входа CRT
int wmain(int argc, wchar_t** argv) {
    // IPC помощников передаёт байты: CRT не должен менять LF и обрывать ввод на ^Z.
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    std::vector<std::string> strings;
    strings.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) strings.push_back(b3ed::platform::win::utf8(argv[i]));
    std::vector<char*> arguments;
    arguments.reserve(static_cast<std::size_t>(argc) + 1);
    for (auto& value : strings) arguments.push_back(value.data());
    arguments.push_back(nullptr);
    return b3ed_main(argc, arguments.data());
}
#else
int main(int argc, char** argv) {
    // SDL/X11 конвертирует UTF-8 заголовки через LC_CTYPE. Инициализируем её до
    // запуска работников; числовая локаль остаётся C для конфигов и аргументов CLI.
    // NOLINTBEGIN(concurrency-mt-unsafe): main до запуска работников.
    const char* locale = std::setlocale(LC_CTYPE, "");
    if (!locale || std::string_view(locale) == "C" || std::string_view(locale) == "POSIX")
        (void)std::setlocale(LC_CTYPE, "C.UTF-8");
    // NOLINTEND(concurrency-mt-unsafe)
    return b3ed_main(argc, argv);
}
#endif
