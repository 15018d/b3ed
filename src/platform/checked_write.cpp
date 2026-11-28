// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Проверяемая публикация: отдельные создание/замена, контроль исходной версии и отмена.
#include "platform/fs.hpp"
#include <algorithm>
#include <cerrno>
#include <map>
#include <memory>
#include <mutex>
#ifdef _WIN32
#include "platform/windows.hpp"
#endif

namespace b3ed::fs {
namespace {
struct PathLess {
    bool operator()(const std::filesystem::path& a, const std::filesystem::path& b) const {
#ifdef _WIN32
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
#else
        return a < b;
#endif
    }
};
struct WriteLocks {
    std::mutex guard;
    std::map<std::filesystem::path, std::weak_ptr<std::mutex>, PathLess> entries;
};
std::shared_ptr<std::mutex> write_mutex(const std::filesystem::path& path) {
    // Процессное время жизни: отложенная уборка может пережить деструкторы main.
    // Registry ограничен живыми операциями, но не уничтожается при std::exit.
    static auto* const locks = new WriteLocks;  // NOLINT(cppcoreguidelines-owning-memory): процессный registry
    const std::scoped_lock lock(locks->guard);
    std::erase_if(locks->entries, [](const auto& entry) { return entry.second.expired(); });
    auto& entry = locks->entries[path];
    auto mutex = entry.lock();
    if (!mutex) { mutex = std::make_shared<std::mutex>(); entry = mutex; }
    return mutex;
}
Result<std::filesystem::file_status> target_status(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error && error != std::errc::no_such_file_or_directory) return Error{error.value(), error.message()};
    return status;
}
}
WriteOutcome write_file_checked(const std::filesystem::path& path, std::string_view text,
    const std::optional<std::string>& expected, const std::function<bool()>& cancelled) {
    WriteOutcome outcome;
    const auto run = [&]() -> Status {
        if (const auto status = check_path_support(path); !status) return status;
        const auto cancel = [&]() -> Status {
            if (cancelled && cancelled()) return Error{kErrorWriteCancelled, "File write cancelled before publication"};
            return {};
        };
        if (const auto ready = cancel(); !ready) return ready;
        std::error_code error;
        // canonical(parent) сохраняет семантику link/..; только конечное имя не
        // разыменовывается. Родитель должен существовать, каталоги не создаём.
        const auto parent = std::filesystem::canonical(path.has_parent_path() ? path.parent_path()
                                                                             : std::filesystem::path("."), error);
        if (error) return Error{error.value(), error.message()};
        const auto target = parent / path.filename();
        const auto mutex = write_mutex(target);
        const std::unique_lock ownership(*mutex, std::try_to_lock);
        if (!ownership.owns_lock()) return Error{kErrorConflict, "Another checked write owns this path"};
        const auto status = target_status(target);
        if (!status) return status.error();
        if (!expected && std::filesystem::exists(*status)) return Error{kErrorExists, "File already exists"};
        if (expected && !std::filesystem::is_regular_file(*status))
            return Error{kErrorConflict, "Replacement requires an existing regular file, without a symlink"};
        std::optional<std::string> revision;
        if (expected) {
            const auto before = file_revision(target);
            if (!before) return before.error();
            if (!*before) return Error{kErrorConflict, "File disappeared before reading"};
            const auto original = read_file_bounded(target, expected->size(), cancelled);
            if (!original) {
                if (original.error().code == ECANCELED)
                    return Error{kErrorWriteCancelled, "File write cancelled before publication"};
                if (original.error().code == kErrorTooLarge || original.error().code == kErrorNotRegular)
                    return Error{kErrorConflict, "File contents differ from expected_text"};
                return original.error();
            }
            const auto after = file_revision(target);
            if (!after) return after.error();
            if (*original != *expected)
                return Error{kErrorConflict, "File changed since expected_text"};
            revision = *after;
            if (*before != *after) {
                return Error{kErrorConflict, "File changed since expected_text"};
            }
        }
        if (const auto ready = cancel(); !ready) return ready;
        auto file = AtomicFile::create(target);
        if (!file) return file.error();
        if (file->target() != target) return Error{kErrorConflict, "File path changed before writing"};
        while (!text.empty()) {
            if (const auto ready = cancel(); !ready) return ready;
            const auto chunk = text.substr(0, std::min(text.size(), std::size_t{65536}));
            if (const auto written = file->write(chunk); !written) return written;
            text.remove_prefix(chunk.size());
        }
        return file->commit_checked(!expected, [&]() -> Status {
            const auto current_status = target_status(target);
            if (!current_status) return current_status.error();
            if (!expected && std::filesystem::exists(*current_status)) return Error{kErrorExists, "File already exists"};
            if (expected) {
                if (!std::filesystem::is_regular_file(*current_status)) return Error{kErrorConflict, "File type changed before publication"};
                const auto current = file_revision(target);
                if (!current) return current.error();
                if (*current != revision) {
                    return Error{kErrorConflict, "File changed before publication"};
                }
            }
            // После потенциально долгих stat/read/flush отмена проверяется снова.
            return cancel();
        }, outcome.published);
    };
    if (const auto result = run(); !result) outcome.error = result.error();
    return outcome;
}
}  // namespace b3ed::fs
