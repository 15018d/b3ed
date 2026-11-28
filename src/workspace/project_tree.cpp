// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/project_tree.hpp"

#include <functional>
#include <unordered_map>
#include <utility>

#include "platform/fs.hpp"

namespace b3ed {

ProjectTree::ProjectTree(const std::filesystem::path& root, FileFilter filter)
    : root_(std::make_unique<Node>()), filter_(std::move(filter)) {
    if (const auto status = fs::check_path_support(root); !status) {
        root_->path = root;
        root_->name = fs::to_utf8(root);
        root_->is_dir = true;
        root_->loaded = true;
        root_->error = status.error().message;
        return;
    }
    std::error_code ec;
    std::filesystem::path abs = std::filesystem::absolute(root, ec).lexically_normal();
    if (!abs.has_filename() && abs.has_relative_path()) abs = abs.parent_path();
    root_->path = std::move(abs);
    root_->name = fs::to_utf8(root_->path.filename());
    if (root_->name.empty()) root_->name = fs::to_utf8(root_->path);  // корень диска
    root_->is_dir = true;
    expand(*root_);
}

void ProjectTree::set_filter(FileFilter filter) {
    if (filter == filter_) return;
    filter_ = std::move(filter);
    refresh();
}

void ProjectTree::load(Node& dir) {
    // Старые дети — по имени, чтобы сохранить их раскрытость и загруженное поддерево.
    std::unordered_map<std::string, std::unique_ptr<Node>> old;
    for (auto& c : dir.children) old.emplace(c->name, std::move(c));
    dir.children.clear();
    dir.loaded = true;
    auto entries = list_directory(dir.path, filter_);
    if (!entries) {
        dir.error = entries.error().message;
        return;
    }
    dir.error.clear();
    for (DirEntry& e : *entries) {
        std::unique_ptr<Node> node;
        if (auto it = old.find(e.name); it != old.end() && it->second->is_dir == e.is_dir) {
            node = std::move(it->second);
        } else {
            node = std::make_unique<Node>();
            node->name = std::move(e.name);
            node->path = dir.path / fs::from_utf8(node->name);
            node->is_dir = e.is_dir;
        }
        node->parent = &dir;
        node->depth = dir.depth + 1;
        dir.children.push_back(std::move(node));
    }
}

void ProjectTree::expand(Node& node) {
    if (!node.is_dir) return;
    if (!node.loaded) load(node);
    node.expanded = true;
    changed();
}

void ProjectTree::collapse(Node& node) {
    if (!node.expanded) return;
    node.expanded = false;
    changed();
}

void ProjectTree::toggle(Node& node) { node.expanded ? collapse(node) : expand(node); }

void ProjectTree::refresh() {
    // Перечитываем каталоги, которые уже были загружены (сверху вниз).
    const std::function<void(Node&)> visit = [&](Node& n) {
        if (!n.is_dir || !n.loaded) return;
        load(n);
        for (auto& c : n.children) visit(*c);
    };
    visit(*root_);
    changed();
}

bool ProjectTree::refresh_directory(const std::filesystem::path& dir) {
    Node* node = nullptr;
    const std::function<void(Node&)> find = [&](Node& n) {
        if (node || !n.is_dir || !n.loaded) return;
        if (n.path == dir) {
            node = &n;
            return;
        }
        for (auto& c : n.children) find(*c);
    };
    find(*root_);
    if (!node) return false;
    load(*node);
    changed();
    return true;
}

std::vector<std::filesystem::path> ProjectTree::loaded_directories() const {
    std::vector<std::filesystem::path> out;
    const std::function<void(const Node&)> visit = [&](const Node& n) {
        if (!n.is_dir || !n.loaded) return;
        out.push_back(n.path);
        for (const auto& c : n.children) visit(*c);
    };
    visit(*root_);
    return out;
}

ProjectTree::Node* ProjectTree::reveal(const std::filesystem::path& path) {
    std::error_code ec;
    const std::filesystem::path abs = std::filesystem::absolute(path, ec).lexically_normal();
    const std::filesystem::path rel = abs.lexically_relative(root_->path);
    if (rel.empty() || *rel.begin() == "..") return nullptr;
    Node* node = root_.get();
    for (const auto& part : rel) {
        if (part == ".") continue;
        if (!node->expanded) expand(*node);
        const std::string name = fs::to_utf8(part);
        Node* next = nullptr;
        for (auto& c : node->children)
            if (c->name == name) next = c.get();
        if (!next) return nullptr;
        node = next;
    }
    return node;
}

const std::vector<ProjectTree::Node*>& ProjectTree::rows() {
    if (!rows_dirty_) return rows_;
    rows_.clear();
    const std::function<void(Node&)> visit = [&](Node& n) {
        rows_.push_back(&n);
        if (n.expanded)
            for (auto& c : n.children) visit(*c);
    };
    visit(*root_);
    rows_dirty_ = false;
    return rows_;
}

}  // namespace b3ed
