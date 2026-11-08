// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/path_picker.hpp"

#include <format>
#include <memory>
#include <utility>

#include "platform/fs.hpp"

namespace b3ed::ui {
namespace {

constexpr std::string_view kUp = "..";
constexpr std::string_view kThisFolder = "<this folder>";
constexpr std::string_view kSaveTyped = "<save typed>";
constexpr std::string_view kOpenTyped = "<open typed>";

// Каталог текущего запроса — читается один раз, пока пользователь набирает имя в нём.
struct ListingCache {
    std::filesystem::path dir;
    std::vector<DirEntry> entries;
    std::string error;
    bool valid = false;
};

}  // namespace

std::string directory_query(const std::filesystem::path& dir) {
    std::string s = fs::to_utf8(dir);
    // Домашний каталог — "~" (короче; split_path_query понимает его обратно).
    if (const auto home = fs::home_dir()) {
        const std::string h = fs::to_utf8(home->lexically_normal());
        if (!h.empty() && h != "/" && s.starts_with(h) && (s.size() == h.size() || s[h.size()] == '/' || s[h.size()] == '\\'))
            s = "~" + s.substr(h.size());
    }
    if (s.empty() || (s.back() != '/' && s.back() != '\\'))
        s.push_back(static_cast<char>(std::filesystem::path::preferred_separator));
    return s;
}

QuickPanelSpec make_path_picker(const PathPickerOptions& options, std::function<void(std::filesystem::path)> on_pick,
                                std::function<void(std::string)> set_query) {
    const PathPickerMode mode = options.mode;
    const std::filesystem::path base = options.start_dir;
    auto cache = std::make_shared<ListingCache>();
    const FileFilter filter = options.filter;

    const auto listing = [cache, filter](const std::filesystem::path& dir) -> const ListingCache& {
        if (!cache->valid || cache->dir != dir) {
            cache->dir = dir;
            cache->valid = true;
            cache->entries.clear();
            cache->error.clear();
            if (auto list = list_directory(dir, filter)) {
                cache->entries = std::move(*list);
            } else {
                cache->error = list.error().message;
            }
        }
        return *cache;
    };

    QuickPanelSpec spec;
    switch (mode) {
        case PathPickerMode::kOpenFile:
            spec.name = "open_file";
            spec.placeholder = "File to open";
            break;
        case PathPickerMode::kOpenFolder:
            spec.name = "open_folder";
            spec.placeholder = "Folder to open";
            break;
        case PathPickerMode::kSaveFile:
            spec.name = "save_as";
            spec.placeholder = "Save as";
            break;
    }
    spec.initial_text = directory_query(base) + (mode == PathPickerMode::kSaveFile ? options.suggested_name : "");
    spec.empty_text = "No matching files";

    spec.items = [mode, base, listing](std::string_view query) {
        const PathQuery q = split_path_query(query, base);
        const ListingCache& l = listing(q.dir);
        std::vector<QuickItem> special;
        std::vector<QuickItem> entries;
        // Особые пункты — первыми: Enter по умолчанию делает самое ожидаемое.
        if (mode == PathPickerMode::kOpenFolder && q.name.empty())
            special.push_back({.id = std::string(kThisFolder), .label = "Open this folder", .detail = fs::to_utf8(q.dir)});
        if (mode == PathPickerMode::kSaveFile && !q.name.empty()) {
            std::error_code ec;
            const bool exists = std::filesystem::exists(q.dir / fs::from_utf8(q.name), ec);
            special.push_back({.id = std::string(kSaveTyped), .label = std::format("Save as {}", q.name),
                               .detail = exists ? "replaces the existing file" : fs::to_utf8(q.dir)});
        }
        if (q.name.empty() && q.dir.has_relative_path())
            special.push_back({.id = std::string(kUp), .label = "../", .detail = "parent folder"});
        for (const DirEntry& e : l.entries) {
            if (mode == PathPickerMode::kOpenFolder && !e.is_dir) continue;
            entries.push_back({.id = e.name, .label = e.is_dir ? e.name + "/" : e.name, .hint = e.is_dir ? "folder" : ""});
        }
        fuzzy_filter(entries, q.name);
        // Набранное имя не нашлось — Enter откроет его как новый файл.
        if (mode == PathPickerMode::kOpenFile && !q.name.empty() && entries.empty())
            special.push_back({.id = std::string(kOpenTyped), .label = std::format("Open {}", q.name), .detail = "new file"});
        special.insert(special.end(), std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
        return special;
    };

    spec.on_complete = [base](const QuickItem& item, std::string_view query) -> std::optional<std::string> {
        const PathQuery q = split_path_query(query, base);
        if (item.id == kUp) return directory_query(q.dir.parent_path());
        if (item.id == kThisFolder || item.id == kSaveTyped || item.id == kOpenTyped) return std::nullopt;
        const bool dir = item.label.ends_with('/');
        return dir ? directory_query(q.dir / fs::from_utf8(item.id)) : directory_query(q.dir) + item.id;
    };

    spec.on_accept = [mode, base, on_pick = std::move(on_pick), set_query = std::move(set_query)](
                         const QuickItem* item, std::string_view query) {
        const PathQuery q = split_path_query(query, base);
        if (!item) return QuickAccept::kKeepOpen;
        if (item->id == kUp) {
            set_query(directory_query(q.dir.parent_path()));
            return QuickAccept::kKeepOpen;
        }
        if (item->id == kThisFolder) {
            on_pick(q.dir);
            return QuickAccept::kClose;
        }
        if (item->id == kSaveTyped || item->id == kOpenTyped) {
            on_pick(q.dir / fs::from_utf8(q.name));
            return QuickAccept::kClose;
        }
        const std::filesystem::path path = q.dir / fs::from_utf8(item->id);
        if (item->label.ends_with('/')) {  // каталог — войти
            set_query(directory_query(path));
            return QuickAccept::kKeepOpen;
        }
        if (mode == PathPickerMode::kOpenFolder) return QuickAccept::kKeepOpen;
        on_pick(path);  // файл: открыть или сохранить поверх (пункт показан с пометкой)
        return QuickAccept::kClose;
    };
    return spec;
}

}  // namespace b3ed::ui
