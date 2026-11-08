// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <charconv>
#include <cstdlib>
#include <cstdio>
#include <span>
#include <string_view>

#include "core/log.hpp"

#ifdef B3ED_HAS_GUI
#include "app/gui_app.hpp"
#endif

namespace {

constexpr std::string_view kUsage =
    "usage: b3ed [file] [options]\n"
    "  --font <name|path>     font family (fontconfig query) or font file\n"
    "  --font-size <px>       font size in logical pixels (default 15)\n"
    "  --screenshot <file>    render one frame to PNG and exit\n"
    "  --scroll <lines>       initial scroll position (with --screenshot)\n"
    "  --exec <command>       run a command before the first frame (repeatable;\n"
    "                         e.g. editor.select_all or type:text)\n"
    "  --version              print version\n"
    "\n"
    "environment: B3ED_LOG=trace|debug|info|warn|error  log level\n";

// Уровень лога из B3ED_LOG (без пересборки: B3ED_LOG=debug b3ed file).
void apply_log_level_from_env() {
    const char* env = std::getenv("B3ED_LOG");  // NOLINT(concurrency-mt-unsafe): до запуска потоков
    if (!env) return;
    using b3ed::log::Level;
    const std::string_view v(env);
    if (v == "trace") b3ed::log::set_level(Level::Trace);
    else if (v == "debug") b3ed::log::set_level(Level::Debug);
    else if (v == "info") b3ed::log::set_level(Level::Info);
    else if (v == "warn") b3ed::log::set_level(Level::Warn);
    else if (v == "error") b3ed::log::set_level(Level::Error);
}

void print(std::FILE* f, std::string_view s) { std::fwrite(s.data(), 1, s.size(), f); }

[[maybe_unused]] bool parse_float(std::string_view s, float& out) {
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && ptr == s.data() + s.size();
}

}  // namespace

int main(int argc, char** argv) {
    apply_log_level_from_env();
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
        if (a == "--help" || a == "-h") {
            print(stdout, kUsage);
            return 0;
        }
#ifdef B3ED_HAS_GUI
        const bool has_value = i + 1 < args.size();
        if (a == "--font" && has_value) {
            options.font = args[++i];
        } else if (a == "--font-size" && has_value) {
            if (!parse_float(args[++i], options.font_size) || options.font_size < 4 || options.font_size > 200) {
                std::fputs("b3ed: invalid --font-size\n", stderr);
                return 2;
            }
        } else if (a == "--screenshot" && has_value) {
            options.screenshot = std::filesystem::path(args[++i]);
        } else if (a == "--scroll" && has_value) {
            if (!parse_float(args[++i], options.scroll_lines)) {
                std::fputs("b3ed: invalid --scroll\n", stderr);
                return 2;
            }
        } else if (a == "--exec" && has_value) {
            options.exec.emplace_back(args[++i]);
        } else if (!a.starts_with("--") && !options.file) {
            options.file = std::filesystem::path(a);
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
