// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Реестр строится до публикации, затем читается как неизменяемый снимок.
// Копия дёшева: манифесты разделяются и не изменяются; адреса описаний стабильны.
#include <memory>

#include "packages/manifest.hpp"

namespace b3ed::packages {
class Registry {
public:
    Status add(std::string_view source);
    const std::vector<std::shared_ptr<const Manifest>>& packages() const noexcept { return packages_; }
    const Manifest* package(std::string_view id) const;
    const LanguageDefinition* language(std::string_view id) const;
    const LanguageServer* server(std::string_view name) const;

private:
    std::vector<std::shared_ptr<const Manifest>> packages_;
    std::size_t source_bytes_ = 0;
    std::size_t languages_ = 0;
    std::size_t servers_ = 0;
};
const Registry& builtin_registry();
}  // namespace b3ed::packages
