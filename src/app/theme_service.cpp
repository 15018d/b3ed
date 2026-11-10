// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "app/theme_service.hpp"

#include <algorithm>
#include <fstream>
#include <utility>

#include "core/utf8.hpp"
#include "platform/fs.hpp"

namespace b3ed::app {
std::optional<std::filesystem::path> color_theme_path(std::string_view id,
                                                    const std::filesystem::path& config_dir) {
    if (id == "dark" || id == "light" || id.empty() || id.find('\0') != std::string_view::npos ||
        !utf8::is_valid(id)) return std::nullopt;
    const auto path = fs::from_utf8(id);
    if (!path.is_absolute() && config_dir.empty()) return std::nullopt;
    return path.is_absolute() ? path : config_dir / path;
}
namespace {
Result<ui::ColorTheme> load_theme(const std::string& id, const std::filesystem::path& directory) {
    if (id == "dark" || id == "light") return ui::builtin_color_theme(id);
    const auto path = color_theme_path(id, directory);
    if (!path) return Error{0, "Invalid color_theme: expected dark, light or a UTF-8 JSON path"};
    std::error_code error;
    if (!std::filesystem::is_regular_file(*path, error))
        return Error{0, "Color theme is not a regular file: " + id};
    std::ifstream stream(*path, std::ios::binary);
    if (!stream) return Error{0, "Cannot open color theme: " + id};
    std::string text((std::size_t{256} * 1024) + 1, '\0');
    stream.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (stream.bad()) return Error{0, "Cannot read color theme: " + id};
    text.resize(static_cast<std::size_t>(stream.gcount()));
    auto result = ui::parse_color_theme(text);
    if (!result) return Error{0, id + ": " + result.error().message};
    return result;
}
std::vector<ThemeChoice> choices(const std::filesystem::path& directory,
                                const std::stop_token& stop) {
    std::vector<ThemeChoice> result{{"dark", "b3ed Dark"}, {"light", "b3ed Light"}};
    if (directory.empty()) return result;
    std::error_code error;
    std::filesystem::directory_iterator it(directory / "themes", error);
    for (std::size_t count = 0; !error && it != std::filesystem::directory_iterator{} && count < 512;
         it.increment(error), ++count) {
        if (stop.stop_requested()) break;
        std::error_code entry_error;
        if (!it->is_regular_file(entry_error) || it->path().extension() != ".json") continue;
        const std::string name = fs::to_utf8(it->path().filename());
        if (utf8::is_valid(name)) result.push_back({"themes/" + name, fs::to_utf8(it->path().stem())});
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
std::uint64_t ThemeService::submit(std::string id, std::filesystem::path config_dir) {
    const std::scoped_lock lock(mutex_);
    const auto sequence = ++sequence_;
    pending_ = Job{sequence, std::move(id), std::move(config_dir)};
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
        auto catalog = choices(job->config_dir, stop);
        {
            const std::scoped_lock lock(mutex_);
            if (stop.stop_requested() || sequence_ != job->sequence) continue;
            ready_ = Ready{job->sequence, std::move(result), std::move(catalog)};
        }
        if (wake_) wake_();
    }
}
}  // namespace b3ed::app
