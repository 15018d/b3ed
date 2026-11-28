// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Временный каталог для тестов: создаётся в конструкторе, удаляется со всем
// содержимым в деструкторе.

#include <filesystem>
#include <chrono>
#include <random>
#include <string>

namespace b3ed::test {

// MinGW/Wine и Windows без права создания ссылок могут не поддерживать symlink.
// Другие ошибки остаются настоящими ошибками теста.
inline bool create_test_symlink(const std::filesystem::path& target,
                                const std::filesystem::path& link, bool directory = false) {
    std::error_code error;
    if (directory) std::filesystem::create_directory_symlink(target, link, error);
    else std::filesystem::create_symlink(target, link, error);
#ifdef _WIN32
    if (error == std::errc::function_not_supported || error == std::errc::operation_not_supported ||
        error == std::errc::permission_denied || error.value() == 1314) return false;
#endif
    if (error) throw std::filesystem::filesystem_error("Cannot create test symlink", target, link, error);
    return true;
}

// Меняем только метаданные, не байты: Unix executable bit либо время Windows.
inline void change_file_metadata(const std::filesystem::path& path, bool add = true) {
#ifdef _WIN32
    (void)add;
    std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds(1));
#else
    std::filesystem::permissions(path, std::filesystem::perms::owner_exec,
        add ? std::filesystem::perm_options::add : std::filesystem::perm_options::remove);
#endif
}

class TempDir {
public:
    TempDir() {
        std::random_device rd;
        const auto base = std::filesystem::temp_directory_path();
        for (;;) {
            path_ = base / ("b3ed-test-" + std::to_string(rd()) + std::to_string(rd()));
            if (std::filesystem::create_directory(path_)) break;
        }
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

}  // namespace b3ed::test
