# SPDX-License-Identifier: GPL-3.0-or-later
# Внешние зависимости. Подключаем через FetchContent, чтобы сборка
# была одинаковой на Linux и Windows. Новые библиотеки (SDL3, FreeType,
# HarfBuzz, Lua, tree-sitter, PCRE2) добавляются здесь по мере фаз.
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# ---------------------------------------------------------------- PCRE2 (BSD-3-Clause)
# Регулярные выражения. Берём архив релиза (в нём уже есть sljit для JIT —
# в git-репозитории это подмодуль) и проверяем SHA-256. Подпись архива
# проверена GPG-ключом Nicholas Wilson A95536204A3BB489715231282A98E77EB6F24CA8
# (указан в SECURITY.md проекта как ключ релизов начиная с 10.45).
set(PCRE2_BUILD_PCRE2_8      ON  CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2_16     OFF CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2_32     OFF CACHE BOOL "" FORCE)
set(PCRE2_SUPPORT_JIT        ON  CACHE BOOL "" FORCE)
set(PCRE2_SUPPORT_UNICODE    ON  CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2GREP    OFF CACHE BOOL "" FORCE)
set(PCRE2_BUILD_TESTS        OFF CACHE BOOL "" FORCE)
set(PCRE2_SHOW_REPORT        OFF CACHE BOOL "" FORCE)
set(PCRE2_STATIC_PIC         ON  CACHE BOOL "" FORCE)
set(BUILD_STATIC_LIBS        ON  CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS        OFF CACHE BOOL "" FORCE)
FetchContent_Declare(pcre2
  URL      https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.45/pcre2-10.45.tar.bz2
  URL_HASH SHA256=21547f3516120c75597e5b30a992e27a592a31950b5140e7b8bfde3f192033c4
  DOWNLOAD_DIR "${B3ED_DOWNLOAD_DIR}" DOWNLOAD_NAME pcre2-10.45.tar.bz2
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SYSTEM)  # чужие заголовки — системные: наши -W* на них не срабатывают
FetchContent_MakeAvailable(pcre2)
# Не устанавливаем чужие заголовки и библиотеки вместе с b3ed.
set_property(DIRECTORY ${pcre2_SOURCE_DIR} PROPERTY EXCLUDE_FROM_ALL TRUE)

# ---------------------------------------------------------------- doctest (MIT, только тесты)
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
