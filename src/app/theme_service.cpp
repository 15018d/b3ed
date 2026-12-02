// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/theme_service.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <utility>

#include "app/icon_fonts.hpp"
#include "core/utf8.hpp"
#include "platform/fs.hpp"
#include "render/text/font_locator.hpp"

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
                                                    const std::filesystem::path& config_dir,
                                                    const plugins::Catalog* plugins) {
    if (ui::is_builtin_color_theme(id)) return std::nullopt;
    if (id.starts_with("plugin:")) {
        const auto* resource = plugins ? plugins->resource(id, plugins::ResourceKind::ColorTheme) : nullptr;
        return resource ? std::optional(resource->path) : std::nullopt;
    }
    return theme_path(id, config_dir);
}
std::optional<std::filesystem::path> icon_theme_path(std::string_view id,
                                                   const std::filesystem::path& config_dir,
                                                   const plugins::Catalog* plugins) {
    if (id == "builtin" || id == "none") return std::nullopt;
    if (id.starts_with("plugin:")) {
        const auto* resource = plugins ? plugins->resource(id, plugins::ResourceKind::IconTheme) : nullptr;
        return resource ? std::optional(resource->path) : std::nullopt;
    }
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
Result<ui::ColorTheme> load_theme(const std::string& id, const std::filesystem::path& directory,
                                  const plugins::Catalog* catalog, std::vector<std::string>& warnings) {
    if (ui::is_builtin_color_theme(id)) return ui::builtin_color_theme(id);
    if (id.starts_with("plugin:")) {
        const auto* resource = catalog ? catalog->resource(id, plugins::ResourceKind::ColorTheme) : nullptr;
        if (!resource) {
            if (catalog) warnings.push_back("Color theme is unavailable; using b3ed Dark: " + id);
            return ui::builtin_color_theme("dark");
        }
        return ui::parse_color_theme(resource->text);
    }
    const auto path = color_theme_path(id, directory);
    if (!path) return Error{0, "Invalid color_theme: expected a built-in ID or a UTF-8 JSON path"};
    const auto text = read_theme(*path, id);
    if (!text) return text.error();
    auto result = ui::parse_color_theme(*text);
    if (!result) return Error{0, id + ": " + result.error().message};
    return result;
}
Result<ui::IconTheme> load_icons(const std::string& id, const std::filesystem::path& directory,
                                 float size, const json::Value& overrides,
                                 const std::function<bool()>& cancelled, const plugins::Catalog* catalog) {
    ui::IconTheme theme = ui::builtin_icon_theme();
    if (id == "none") {
        theme.enabled = false;
        return theme;
    }
    auto resource_directory = directory;
    std::filesystem::path resource_root;
    if (id.starts_with("plugin:")) {
        const auto* resource = catalog ? catalog->resource(id, plugins::ResourceKind::IconTheme) : nullptr;
        if (!resource) {
            if (catalog) theme.warnings.push_back("Icon theme is unavailable; using b3ed File Icons: " + id);
            return theme;  // overrides могут ссылаться на удалённые id: fallback должен быть применим
        }
        auto result = ui::parse_icon_theme(resource->text);
        if (!result) return result.error();
        theme = std::move(*result);
        resource_directory = resource->path.parent_path();
        resource_root = resource->root;
    } else if (id != "builtin") {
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
    const auto status = prepare_icon_fonts(*merged, resource_directory, directory, overrides, size, cancelled, resource_root);
    if (!status) return status.error();
    return std::move(*merged);
}
std::vector<ThemeChoice> choices(const std::filesystem::path& directory,
                                const std::stop_token& stop, bool icons, const plugins::Catalog* catalog) {
    std::vector<ThemeChoice> result;
    if (icons) {
        result.push_back({"builtin", "b3ed File Icons"});
        result.push_back({"none", "None"});
    } else {
        for (auto id : ui::builtin_color_theme_ids())
            result.push_back({std::string(id), ui::builtin_color_theme(id).name});
    }
    const auto builtin_count = static_cast<std::ptrdiff_t>(result.size());
    const std::string folder = icons ? "icon_themes" : "themes";
    if (catalog) {
        const auto kind = icons ? plugins::ResourceKind::IconTheme : plugins::ResourceKind::ColorTheme;
        for (const auto& resource : catalog->resources)
            if (resource.kind == kind) result.push_back({resource.id, resource.label});
    }
    std::error_code error;
    const auto local = directory.empty() ? std::filesystem::directory_iterator{} : std::filesystem::directory_iterator(directory / folder, error);
    auto it = local;
    for (std::size_t count = 0; !error && it != std::filesystem::directory_iterator{} && count < 512;
         it.increment(error), ++count) {
        if (stop.stop_requested()) break;
        std::error_code entry_error;
        if (!it->is_regular_file(entry_error) || it->path().extension() != ".json") continue;
        const std::string name = fs::to_utf8(it->path().filename());
        if (utf8::is_valid(name)) result.push_back({std::format("{}/{}", folder, name), fs::to_utf8(it->path().stem())});
    }
    std::sort(result.begin() + builtin_count, result.end(), [](const ThemeChoice& a, const ThemeChoice& b) {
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
std::uint64_t ThemeService::submit(std::string id, std::filesystem::path config_dir,
                                   std::string icons_id, float icon_size,
                                   json::Value icon_overrides,
                                   std::shared_ptr<const plugins::Catalog> plugins,
                                   bool list_fonts, std::string preview_id) {
    const std::scoped_lock lock(mutex_);
    const auto sequence = ++sequence_;
    pending_ = Job{sequence,
                   std::move(id),
                   std::move(config_dir),
                   std::move(icons_id),
                   icon_size,
                   std::move(icon_overrides),
                   std::move(plugins),
                   list_fonts,
                   std::move(preview_id),};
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
        std::vector<std::string> warnings;
        auto result = load_theme(job->id, job->config_dir, job->plugins.get(), warnings);
        std::optional<Preview> preview;
        if (!job->preview_id.empty() && !stop.stop_requested() && sequence_ == job->sequence) {
            std::vector<std::string> preview_warnings;
            auto candidate = load_theme(job->preview_id, job->config_dir, job->plugins.get(), preview_warnings);
            if (!preview_warnings.empty() && candidate)
                candidate = Error{0, std::move(preview_warnings.front())};
            preview = Preview{std::move(job->preview_id), std::move(candidate)};
        }
        if (stop.stop_requested() || sequence_ != job->sequence) continue;
        auto icons = load_icons(job->icons_id, job->config_dir, job->icon_size, job->icon_overrides,
            [&] { return stop.stop_requested() || sequence_ != job->sequence; }, job->plugins.get());
        auto catalog = choices(job->config_dir, stop, false, job->plugins.get());
        auto icon_catalog = choices(job->config_dir, stop, true, job->plugins.get());
        std::optional<Result<std::vector<std::string>>> fonts;
        if (job->list_fonts && !stop.stop_requested() && sequence_ == job->sequence)
            fonts = render::list_font_families();
        {
            const std::scoped_lock lock(mutex_);
            if (stop.stop_requested() || sequence_ != job->sequence) continue;
            const bool uses_plugins = job->id.starts_with("plugin:") || job->icons_id.starts_with("plugin:") ||
                (preview && preview->id.starts_with("plugin:")) ||
                (job->plugins && !job->plugins->resources.empty());
            ready_ = Ready{
                job->sequence,           std::move(result),   std::move(catalog), std::move(icons),
                std::move(icon_catalog), std::move(warnings), job->plugins,       uses_plugins,
                std::move(fonts), std::move(preview),
            };
        }
        if (wake_) wake_();
    }
}
}  // namespace b3ed::app
