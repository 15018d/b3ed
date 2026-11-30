// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Локальные .gitignore для фонового обхода. Неизменяемые цепочки разделяют правила
// родителей; исключённые каталоги не открываются, Git и его индекс не нужны.
#include <filesystem>
#include <functional>
#include <memory>
#include <string_view>

#include "core/result.hpp"

namespace b3ed {
class IgnoreFiles {
public:
    struct Rules;
    using Scope = std::shared_ptr<const Rules>;
    using Cancelled = std::function<bool()>;
    using Report = std::function<void(const std::filesystem::path&, std::string_view)>;
    explicit IgnoreFiles(Cancelled cancelled, Report report = {});
    Scope enter(const std::filesystem::path& directory, Scope parent = {});
    // Применяет родительские файлы от base до directory. true — корень исключён.
    bool root(const std::filesystem::path& base, const std::filesystem::path& directory,
              Scope& scope);
    bool excluded(const Scope& scope, const std::filesystem::path& path, bool directory) const;
    static Result<Scope> parse(const std::filesystem::path& directory, std::string_view text,
                               Scope parent = {}, const Cancelled& cancelled = {});

private:
    Cancelled cancelled_;
    Report report_;
    std::size_t pattern_bytes_ = 0;
    std::size_t patterns_ = 0;
};
}  // namespace b3ed
