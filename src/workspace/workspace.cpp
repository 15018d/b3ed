// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/workspace.hpp"

#include <algorithm>
#include <utility>

#include "workspace/file_ops.hpp"
#include "platform/fs.hpp"

namespace b3ed {
namespace {

std::optional<std::filesystem::path> resolved_path(const std::filesystem::path& path) {
    if (!fs::check_path_support(path)) return std::nullopt;
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    if (error) return std::nullopt;
    auto resolved = std::filesystem::weakly_canonical(absolute, error);
    if (error) return std::nullopt;
    return resolved;
}

}  // namespace

bool same_file(const std::filesystem::path& a, const std::filesystem::path& b) {
    if (a == b) return true;
    std::error_code ec;
    if (std::filesystem::equivalent(a, b, ec)) return true;
    if (!ec) return false;  // оба существуют и различны
    // Хотя бы одного ещё нет на диске (новый файл): сравниваем нормализованные пути.
    const auto na = resolved_path(a);
    if (!na) return false;
    const auto nb = resolved_path(b);
    return nb && *na == *nb;
}

Result<Workspace::Opened> Workspace::open(const std::filesystem::path& path) {
    if (Buffer* existing = find(path)) return Opened{existing, false};
    auto buffer = Buffer::open(path);
    if (!buffer) return Error{buffer.error()};
    return Opened{&add(std::move(*buffer)), true};
}

Buffer& Workspace::new_untitled(std::string_view text) {
    int number = 1;
    while (std::ranges::any_of(buffers_, [&](const auto& b) { return b->untitled_number() == number; })) ++number;
    auto doc = text.empty() ? std::make_shared<Document>() : std::make_shared<Document>(text, LineEnding::LF);
    return add(std::make_unique<Buffer>(std::move(doc), number));
}

Buffer& Workspace::add(std::unique_ptr<Buffer> buffer) {
    buffer->set_file_verifier(verifier_);
    buffer->auto_save().configure(mode_, delay_);
    buffers_.push_back(std::move(buffer));
    return *buffers_.back();
}
Buffer& Workspace::add_recovered(std::unique_ptr<Buffer> buffer, std::string name) {
    int number = 1;
    while (std::ranges::any_of(buffers_,
                               [&](const auto& b) { return b->untitled_number() == number; }))
        ++number;
    buffer->recover_as_untitled(number, std::move(name));
    return add(std::move(buffer));
}
void Workspace::set_file_verifier(std::shared_ptr<FileVerifier> verifier) {
    verifier_ = std::move(verifier);
    for (const auto& buffer : buffers_) buffer->set_file_verifier(verifier_);
}

Buffer* Workspace::find(const std::filesystem::path& path) const {
    // Обычный запрос из UI уже содержит путь буфера. Сначала сравниваем имена
    // всех буферов без I/O; stat/canonical нужны только для поиска по алиасу.
    for (const auto& b : buffers_)
        if (b->path() && *b->path() == path) return b.get();
    for (const auto& b : buffers_)
        if (b->path() && same_file(*b->path(), path)) return b.get();
    return nullptr;
}

Buffer* Workspace::find(std::uint64_t id) const {
    for (const auto& b : buffers_)
        if (b->id() == id) return b.get();
    return nullptr;
}

void Workspace::close(const Buffer& buffer) {
    const auto it = std::ranges::find_if(buffers_, [&](const auto& b) { return b.get() == &buffer; });
    if (it == buffers_.end()) return;
    if (const auto& path = (*it)->path()) {
        std::erase_if(closed_, [&](const auto& p) { return same_file(p, *path); });
        closed_.push_back(*path);
        if (closed_.size() > kMaxClosed) closed_.erase(closed_.begin());
    }
    buffers_.erase(it);
}

std::optional<std::filesystem::path> Workspace::pop_closed() {
    while (!closed_.empty()) {
        std::filesystem::path p = std::move(closed_.back());
        closed_.pop_back();
        if (!find(p)) return p;
    }
    return std::nullopt;
}

std::vector<Buffer*> Workspace::relocate(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::vector<Buffer*> moved;
    for (const auto& b : buffers_) {
        if (!b->path()) continue;
        if (auto p = file_ops::relocated(*b->path(), from, to)) {
            b->set_path(*p);
            moved.push_back(b.get());
        }
    }
    for (auto& p : closed_)
        if (auto r = file_ops::relocated(p, from, to)) p = std::move(*r);
    return moved;
}

void Workspace::set_closed(std::vector<std::filesystem::path> paths) {
    closed_ = std::move(paths);
    if (closed_.size() > kMaxClosed)
        closed_.erase(closed_.begin(), closed_.end() - static_cast<std::ptrdiff_t>(kMaxClosed));
}

std::size_t Workspace::modified_count() const {
    return static_cast<std::size_t>(std::ranges::count_if(buffers_, [](const auto& b) { return b->is_modified(); }));
}

void Workspace::configure_auto_save(AutoSave::Mode mode, std::chrono::milliseconds delay) {
    mode_ = mode;
    delay_ = delay;
    for (const auto& b : buffers_) b->auto_save().configure(mode, delay);
}

std::optional<Buffer::Clock::time_point> Workspace::next_auto_save() const {
    std::optional<Buffer::Clock::time_point> best;
    for (const auto& b : buffers_)
        if (const auto d = b->auto_save().deadline(); d && (!best || *d < *best)) best = d;
    return best;
}

}  // namespace b3ed
