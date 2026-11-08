# SPDX-License-Identifier: GPL-3.0-or-later
# Внешние зависимости. Подключаем через FetchContent, чтобы сборка
# была одинаковой на Linux и Windows. Новые библиотеки (SDL3, FreeType,
# HarfBuzz, Lua, tree-sitter, PCRE2) добавляются здесь по мере фаз.
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

if(B3ED_BUILD_TESTS)
  # doctest — header-only. Его собственный CMakeLists.txt несовместим с CMake 4
  # (cmake_minimum_required < 3.5), поэтому не выполняем его: SOURCE_SUBDIR
  # указывает на несуществующий каталог, и мы сами объявляем INTERFACE-цель.
  FetchContent_Declare(doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG        v2.4.12
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  _no_cmake)
  FetchContent_MakeAvailable(doctest)

  add_library(doctest_headers INTERFACE)
  target_include_directories(doctest_headers SYSTEM INTERFACE ${doctest_SOURCE_DIR})
  # doctest под Clang всегда тянет <ciso646>, который в C++20 выдаёт #warning.
  target_compile_options(doctest_headers INTERFACE "$<$<CXX_COMPILER_ID:Clang>:-Wno-#warnings>")
  add_library(doctest::doctest ALIAS doctest_headers)
endif()
