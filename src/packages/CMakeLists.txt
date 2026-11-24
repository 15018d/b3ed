# SPDX-License-Identifier: GPL-3.0-or-later
# Пакеты — проверенные данные; модуль не зависит от UI, tree-sitter и LSP-клиента.
add_library(b3ed_packages STATIC manifest.cpp registry.cpp builtin.cpp)
target_link_libraries(b3ed_packages PUBLIC b3ed_core)
b3ed_set_warnings(b3ed_packages)
b3ed_embed_text(b3ed_packages "${PROJECT_SOURCE_DIR}/resources/packages/c-cpp/package.json" package_c_cpp)
foreach(package python json bash go make markdown java xml)
  b3ed_embed_text(b3ed_packages "${PROJECT_SOURCE_DIR}/resources/packages/${package}/package.json" package_${package})
endforeach()
