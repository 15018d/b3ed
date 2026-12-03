// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Снимок каталога для файлового диалога. Один работник, сменяемый запрос и наблюдение
// за каталогом; закрытие не ждёт зависшего I/O. Число оставшихся работников ограничено.
#include <memory>

#include "workspace/file_filter.hpp"

namespace b3ed {
class DirectoryListing {
public:
    struct Snapshot {
        PathQuery query;
        std::vector<DirEntry> entries;
        std::string error;
        bool target_exists = false;
    };
    using Read = std::function<Result<std::vector<DirEntry>>(
        const std::filesystem::path&, const std::function<bool()>&)>;
    DirectoryListing(FileFilter filter, std::function<void()> wake, Read read = {});
    ~DirectoryListing();
    DirectoryListing(const DirectoryListing&) = delete;
    DirectoryListing& operator=(const DirectoryListing&) = delete;
    DirectoryListing(DirectoryListing&&) = delete;
    DirectoryListing& operator=(DirectoryListing&&) = delete;
    void request(PathQuery query);
    bool poll();
    std::shared_ptr<const Snapshot> snapshot() const;

private:
    struct State;
    static void run(const std::shared_ptr<State>& state);
    std::shared_ptr<State> state_;
};
}  // namespace b3ed
