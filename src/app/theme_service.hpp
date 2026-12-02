// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Один фоновый загрузчик тем на окно. Поздний запрос заменяет ожидающий;
// устаревший результат не публикуется. Никакого файлового I/O в paint и выборе темы.
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include "ui/color_theme.hpp"
#include "ui/file_icons.hpp"
#include "plugins/manifest.hpp"

namespace b3ed::app {
struct ThemeChoice {
    std::string id;
    std::string label;
};
std::optional<std::filesystem::path> color_theme_path(std::string_view id,
                                                    const std::filesystem::path& config_dir,
                                                    const plugins::Catalog* plugins = nullptr);
std::optional<std::filesystem::path> icon_theme_path(std::string_view id,
                                                   const std::filesystem::path& config_dir,
                                                   const plugins::Catalog* plugins = nullptr);
class ThemeService {
public:
    struct Preview {
        std::string id;
        Result<ui::ColorTheme> theme;
    };
    struct Ready {
        std::uint64_t sequence;
        Result<ui::ColorTheme> theme;
        std::vector<ThemeChoice> choices;
        Result<ui::IconTheme> icons;
        std::vector<ThemeChoice> icon_choices;
        std::vector<std::string> warnings;
        std::shared_ptr<const plugins::Catalog> plugins;
        bool uses_plugins;
        std::optional<Result<std::vector<std::string>>> fonts;
        std::optional<Preview> preview;
    };
    explicit ThemeService(std::function<void()> wake);
    ~ThemeService();
    ThemeService(const ThemeService&) = delete;
    ThemeService& operator=(const ThemeService&) = delete;
    ThemeService(ThemeService&&) = delete;
    ThemeService& operator=(ThemeService&&) = delete;
    std::uint64_t submit(std::string id, std::filesystem::path config_dir,
                         std::string icons_id = "builtin", float icon_size = 15.0F,
                         json::Value icon_overrides = json::Object{},
                         std::shared_ptr<const plugins::Catalog> plugins = {},
                         bool list_fonts = false, std::string preview_id = {});
    std::optional<Ready> take();
private:
    struct Job {
        std::uint64_t sequence;
        std::string id;
        std::filesystem::path config_dir;
        std::string icons_id;
        float icon_size;
        json::Value icon_overrides;
        std::shared_ptr<const plugins::Catalog> plugins;
        bool list_fonts;
        std::string preview_id;
    };
    void run(const std::stop_token& stop);
    std::function<void()> wake_;
    std::atomic<std::uint64_t> sequence_{0};
    std::mutex mutex_;
    std::condition_variable_any condition_;
    std::optional<Job> pending_;
    std::optional<Ready> ready_;
    std::jthread worker_;
};
}  // namespace b3ed::app
