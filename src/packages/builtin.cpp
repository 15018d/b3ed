// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Поставляемые пакеты проходят тот же парсер и регистрацию, что и любое описание пакета.
#include "packages/registry.hpp"

#include <array>

namespace b3ed::embedded {
extern const std::string_view package_c_cpp;
extern const std::string_view package_python;
extern const std::string_view package_typescript;
extern const std::string_view package_json;
extern const std::string_view package_rust;
extern const std::string_view package_bash;
extern const std::string_view package_go;
}
namespace b3ed::packages {
const Registry& builtin_registry() {
    static const Registry registry = [] {
        using namespace b3ed::embedded;
        // Сохраняем приоритет серверов, если пользователь расширяет пересекающиеся languages.
        const std::array manifests{package_c_cpp, package_python, package_rust, package_go,
                                   package_bash, package_typescript, package_json,};
        Registry result;
        for (const auto manifest : manifests) {
            const auto status = result.add(manifest);
            B3ED_VERIFY(status);
        }
        return result;
    }();
    return registry;
}
}  // namespace b3ed::packages
