// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Дерево открытой папки (боковая панель). Каталоги читаются лениво — при первом
// раскрытии, поэтому открыть даже огромный репозиторий мгновенно. refresh() перечитывает
// загруженные каталоги, сохраняя раскрытые. Без UI: видимые строки — плоский список rows().

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "workspace/file_filter.hpp"

namespace b3ed {

class ProjectTree {
public:
    struct Node {
        std::string name;  // UTF-8
        std::filesystem::path path;
        bool is_dir = false;
        bool expanded = false;
        bool loaded = false;  // дети прочитаны
        std::string error;    // каталог не прочитать (нет прав)
        int depth = 0;
        Node* parent = nullptr;
        std::vector<std::unique_ptr<Node>> children;
    };

    explicit ProjectTree(const std::filesystem::path& root, FileFilter filter = {});

    const std::filesystem::path& root_path() const noexcept { return root_->path; }
    Node& root() noexcept { return *root_; }
    const FileFilter& filter() const noexcept { return filter_; }
    void set_filter(FileFilter filter);

    void expand(Node& node);
    void collapse(Node& node);
    void toggle(Node& node);
    // Перечитать загруженные каталоги (файлы появились/исчезли), раскрытые — остаются.
    void refresh();
    // Перечитать один каталог (событие наблюдателя), если он загружен. true — перечитан.
    bool refresh_directory(const std::filesystem::path& dir);
    // Загруженные каталоги (за ними стоит следить: их содержимое видно или будет видно).
    std::vector<std::filesystem::path> loaded_directories() const;
    // Раскрыть предков файла и вернуть его узел (nullptr — вне папки или исключён).
    Node* reveal(const std::filesystem::path& path);

    // Видимые строки: корень и потомки раскрытых каталогов, в порядке показа.
    const std::vector<Node*>& rows();
    std::uint64_t revision() const noexcept { return revision_; }

private:
    void load(Node& dir);
    void changed() noexcept {
        ++revision_;
        rows_dirty_ = true;
    }

    std::unique_ptr<Node> root_;
    FileFilter filter_;
    std::vector<Node*> rows_;
    bool rows_dirty_ = true;
    std::uint64_t revision_ = 1;
};

}  // namespace b3ed
