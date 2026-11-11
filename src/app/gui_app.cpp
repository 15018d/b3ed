// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Запуск приложения: настройки, окно, GL, шрифты — и цикл EditorApp.

#include "app/gui_app.hpp"

#include "app/editor_app.hpp"

namespace b3ed::app {

int run_gui(const GuiOptions& options) {
    StartupTrace trace;

    // Настройки: встроенные → settings.json → командная строка.
    config::Settings settings(config::builtin_schema());
    {
        std::vector<std::string> languages{"plain"};  // "[plain]" — файлы без языка
        for (const syntax::LanguageSpec& spec : syntax::Languages::builtin().specs())
            languages.emplace_back(spec.id);
        settings.set_known_languages(std::move(languages));
    }
    GuiOptions opts = options;
    if (!opts.settings_file) {
        if (const auto dir = fs::config_dir()) opts.settings_file = *dir / "settings.json";
    }
    if (opts.settings_file) {
        std::error_code error;
        const auto absolute = std::filesystem::absolute(*opts.settings_file, error);
        if (!error) opts.settings_file = absolute.lexically_normal();
    }
    std::string settings_problem;
    if (opts.settings_file) {
        if (auto st = settings.load_user_file(*opts.settings_file); !st)
            settings_problem = st.error().message;
    }
    const auto cli = [&](std::string_view key, json::Value v) {
        if (auto st = settings.set(config::Layer::kCommandLine, key, std::move(v)); !st)
            B3ED_WARN("command line: {}", st.error().message);
    };
    if (opts.font) cli("font_face", *opts.font);
    if (opts.font_size) cli("font_size", *opts.font_size);
    if (opts.text_contrast) cli("text_contrast", *opts.text_contrast);
    trace.mark("settings");

    // Запросы подсветки для файлов из командной строки компилируются в фоне, пока
    // создаются окно и GL-контекст (десятки миллисекунд каждое — параллельно, а не подряд).
    std::vector<std::string_view> warm_languages;
    if (settings.get_bool("syntax_highlighting")) {
        for (const auto& f : opts.files) {
            std::error_code ec;
            if (std::filesystem::is_directory(f, ec)) continue;
            if (const auto id = syntax::Languages::builtin().detect(f, "");
                id && std::ranges::find(warm_languages, *id) == warm_languages.end())
                warm_languages.push_back(*id);
        }
    }
    const std::jthread prewarm([warm_languages] {
        for (const std::string_view id : warm_languages) (void)syntax::Languages::builtin().get(id);
    });

    auto platform = platform::Platform::init();
    if (!platform) {
        B3ED_ERROR("{}", platform.error().message);
        return 1;
    }
    trace.mark("platform");
    // JSON темы и каталог читаются параллельно с созданием окна и шрифтов.
    ThemeService themes([p = &*platform] { p->wake(); });
    const float icon_size = std::round(static_cast<float>(settings.get_number("font_size")));
    themes.submit(settings.get_string("color_theme"),
                  opts.settings_file ? opts.settings_file->parent_path() : std::filesystem::path{},
                  settings.get_string("icon_theme"), icon_size, settings.get("icon_theme_overrides"));
    auto window = platform->create_window({.title = "b3ed", .visible = true});
    if (!window) {
        B3ED_ERROR("{}", window.error().message);
        return 1;
    }
    trace.mark("window+GL");
    auto api = gl::load(&platform::Window::gl_proc_address);
    if (!api) {
        B3ED_ERROR("{}", api.error().message);
        return 1;
    }
    B3ED_INFO("window {}x{} px, scale {:.2f}; video: {}, OpenGL {} ({})", window->pixel_width(),
              window->pixel_height(), window->display_scale(), platform->video_driver(),
              reinterpret_cast<const char*>(api->GetString(gl::kVersion)),
              reinterpret_cast<const char*>(api->GetString(gl::kRenderer)));
    auto renderer = render::Renderer::create(*api);
    if (!renderer) {
        B3ED_ERROR("{}", renderer.error().message);
        return 1;
    }
    trace.mark("renderer");
    renderer->set_text_contrast(static_cast<float>(settings.get_number("text_contrast")));
    auto fonts = render::FontSet::load(
        settings.get_string("font_face"),
        static_cast<float>(settings.get_number("font_size")) * window->display_scale());
    if (!fonts) {
        B3ED_ERROR("{}", fonts.error().message);
        return 1;
    }
    trace.mark("font");
    if (std::round(fonts->size_px()) != icon_size)
        themes.submit(settings.get_string("color_theme"), opts.settings_file ? opts.settings_file->parent_path() : std::filesystem::path{},
                      settings.get_string("icon_theme"), std::round(fonts->size_px()), settings.get("icon_theme_overrides"));
    // Файлы и папка открываются в конструкторе (ошибка одного — сообщение, остальные открываются).
    EditorApp app(*platform, *window, *renderer, std::move(*fonts), settings, opts, trace, themes);
    trace.mark("documents");
    if (!settings_problem.empty()) app.show_error(settings_problem);
    for (const auto& d : settings.diagnostics()) B3ED_WARN("{}", d);
    if (!settings.diagnostics().empty()) app.show_error(settings.diagnostics().front());
    return app.run();
}

}  // namespace b3ed::app
