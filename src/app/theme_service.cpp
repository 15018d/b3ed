// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/theme_service.hpp"
#include "app/icon_fonts.hpp"

#include <algorithm>
#include <fstream>
#include <format>
#include <utility>

#include "core/utf8.hpp"
#include "platform/fs.hpp"

namespace b3ed::app {
namespace {
std::optional<std::filesystem::path> theme_path(std::string_view id,
                                              const std::filesystem::path& config_dir) {
    if (id.empty() || id.find('\0') != std::string_view::npos || !utf8::is_valid(id)) return std::nullopt;
    const auto path = fs::from_utf8(id);
    if (!path.is_absolute() && config_dir.empty()) return std::nullopt;
    return path.is_absolute() ? path : config_dir / path;
}
}
std::optional<std::filesystem::path> color_theme_path(std::string_view id,
                                                    const std::filesystem::path& config_dir) {
    if (id == "dark" || id == "light") return std::nullopt;
    return theme_path(id, config_dir);
}
std::optional<std::filesystem::path> icon_theme_path(std::string_view id,
                                                   const std::filesystem::path& config_dir) {
    if (id == "builtin" || id == "none") return std::nullopt;
    return theme_path(id, config_dir);
}
namespace {
Result<std::string> read_theme(const std::filesystem::path& path, const std::string& id) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error))
        return Error{0, "Theme is not a regular file: " + id};
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return Error{0, "Cannot open theme: " + id};
    std::string text((std::size_t{256} * 1024) + 1, '\0');
    stream.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (stream.bad()) return Error{0, "Cannot read theme: " + id};
    text.resize(static_cast<std::size_t>(stream.gcount()));
    return text;
}
Result<ui::ColorTheme> load_theme(const std::string& id, const std::filesystem::path& directory) {
    if (id == "dark" || id == "light") return ui::builtin_color_theme(id);
    const auto path = color_theme_path(id, directory);
    if (!path) return Error{0, "Invalid color_theme: expected dark, light or a UTF-8 JSON path"};
    const auto text = read_theme(*path, id);
    if (!text) return text.error();
    auto result = ui::parse_color_theme(*text);
    if (!result) return Error{0, id + ": " + result.error().message};
    return result;
}
Result<ui::IconTheme> load_icons(const std::string& id, const std::filesystem::path& directory,
                                 float size, const json::Value& overrides,
                                 const std::function<bool()>& cancelled) {
    ui::IconTheme theme = ui::builtin_icon_theme();
    if (id == "none") {
        theme.enabled = false;
        return theme;
    }
    auto resource_directory = directory;
    if (id != "builtin") {
        const auto path = icon_theme_path(id, directory);
        if (!path) return Error{0, "Invalid icon_theme: expected builtin, none or a UTF-8 JSON path"};
        const auto text = read_theme(*path, id);
        if (!text) return text.error();
        auto result = ui::parse_icon_theme(*text);
        if (!result) return Error{0, id + ": " + result.error().message};
        theme = std::move(*result);
        resource_directory = path->parent_path();
    }
    auto merged = ui::override_icon_theme(theme, overrides);
    if (!merged) return merged.error();
    const auto status = prepare_icon_fonts(*merged, resource_directory, directory, overrides, size, cancelled);
    if (!status) return status.error();
    return std::move(*merged);
}
std::vector<ThemeChoice> choices(const std::filesystem::path& directory,
                                const std::stop_token& stop, bool icons) {
    std::vector<ThemeChoice> result;
    if (icons) {
        result.push_back({"builtin", "b3ed File Icons"});
        result.push_back({"none", "None"});
    } else {
        result.push_back({"dark", "b3ed Dark"});
        result.push_back({"light", "b3ed Light"});
    }
    const std::string folder = icons ? "icon_themes" : "themes";
    if (directory.empty()) return result;
    std::error_code error;
    std::filesystem::directory_iterator it(directory / folder, error);
    for (std::size_t count = 0; !error && it != std::filesystem::directory_iterator{} && count < 512;
         it.increment(error), ++count) {
        if (stop.stop_requested()) break;
        std::error_code entry_error;
        if (!it->is_regular_file(entry_error) || it->path().extension() != ".json") continue;
        const std::string name = fs::to_utf8(it->path().filename());
        if (utf8::is_valid(name)) result.push_back({std::format("{}/{}", folder, name), fs::to_utf8(it->path().stem())});
    }
    std::sort(result.begin() + 2, result.end(), [](const ThemeChoice& a, const ThemeChoice& b) {
        return a.label < b.label;
    });
    return result;
}
}  // namespace
ThemeService::ThemeService(std::function<void()> wake)
    : wake_(std::move(wake)), worker_([this](const std::stop_token& stop) { run(stop); }) {}
ThemeService::~ThemeService() {
    worker_.request_stop();
    condition_.notify_all();
}
std::uint64_t ThemeService::submit(std::string id, std::filesystem::path config_dir, std::string icons_id,
                                   float icon_size, json::Value icon_overrides) {
    const std::scoped_lock lock(mutex_);
    const auto sequence = ++sequence_;
    pending_ = Job{sequence, std::move(id), std::move(config_dir), std::move(icons_id), icon_size, std::move(icon_overrides)};
    ready_.reset();
    condition_.notify_all();
    return sequence;
}
std::optional<ThemeService::Ready> ThemeService::take() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(ready_, std::nullopt);
}
void ThemeService::run(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        std::optional<Job> job;
        {
            std::unique_lock lock(mutex_);
            if (!condition_.wait(lock, stop, [this] { return pending_.has_value(); })) return;
            job = std::exchange(pending_, std::nullopt);
        }
        if (!job) continue;
        auto result = load_theme(job->id, job->config_dir);
        if (stop.stop_requested() || sequence_ != job->sequence) continue;
        auto icons = load_icons(job->icons_id, job->config_dir, job->icon_size, job->icon_overrides,
            [&] { return stop.stop_requested() || sequence_ != job->sequence; });
        auto catalog = choices(job->config_dir, stop, false);
        auto icon_catalog = choices(job->config_dir, stop, true);
        {
            const std::scoped_lock lock(mutex_);
            if (stop.stop_requested() || sequence_ != job->sequence) continue;
            ready_ = Ready{job->sequence, std::move(result), std::move(catalog), std::move(icons), std::move(icon_catalog)};
        }
        if (wake_) wake_();
    }
}
}  // namespace b3ed::app
