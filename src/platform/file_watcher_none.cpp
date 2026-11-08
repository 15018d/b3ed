// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Платформы без наблюдателя (пока — Windows: ReadDirectoryChangesW в плане; macOS: FSEvents).
// Приложение тогда проверяет файлы при возврате фокуса в окно.

#include "platform/file_watcher.hpp"

namespace b3ed::platform {

struct FileWatcher::Impl {};

FileWatcher::FileWatcher(std::function<void()> /*notify*/) : impl_(std::make_unique<Impl>()) {}
FileWatcher::~FileWatcher() = default;
bool FileWatcher::available() const noexcept { return false; }
bool FileWatcher::watch(const std::filesystem::path& /*dir*/) { return false; }
void FileWatcher::unwatch(const std::filesystem::path& /*dir*/) {}
std::vector<std::filesystem::path> FileWatcher::watched() const { return {}; }
std::vector<FileChange> FileWatcher::take_changes() { return {}; }

}  // namespace b3ed::platform
