# SPDX-License-Identifier: GPL-3.0-or-later
# Скорость сборки. Параллельность: Ninja по умолчанию загружает все ядра (nproc + 2 задачи);
# меньше — `cmake --build --preset debug -j 8` или CMAKE_BUILD_PARALLEL_LEVEL=8.
#
# Замеры (16 ядер, ноябрь 2026): чистая сборка упирается в процессор (~1000 с CPU — половина
# на зависимости); 73% времени самого долгого файла (тогда — gui_app.cpp на 3,2 тыс. строк,
# 25 с; теперь разнесён по app_*.cpp, 5–8 с каждый) — генерация кода, разбор
# заголовков — 12%: прекомпилированные заголовки дали −8% CPU и 0 с по часам, линковка всех
# бинарников — ~4 с, поэтому ни PCH, ни быстрого линкера здесь нет.
#
#   B3ED_CCACHE     ccache, если установлен: повторная сборка неизменённого — из кеша
#                   (новый каталог сборки, переключение веток, git stash, reconfigure).
#   B3ED_DOWNLOAD_DIR  общий для всех каталогов сборки кеш архивов зависимостей: новый
#                   каталог (build/tsan, build/clang-asan) не скачивает их заново и
#                   собирается без сети; целостность — по SHA-256, как и при скачивании.
#   B3ED_LINK_JOBS  сколько линковок одновременно (0 — без ограничения): ASan-бинарники
#                   при линковке занимают до ~1 ГБ, на машине с малой памятью — ограничить.

option(B3ED_CCACHE "Cache compilation with ccache when it is installed" ON)
set(B3ED_LINK_JOBS "0" CACHE STRING "Maximum parallel link steps (0 = no limit)")

# ---- кеш архивов зависимостей
if(WIN32 AND DEFINED ENV{LOCALAPPDATA})
  set(_b3ed_cache "$ENV{LOCALAPPDATA}/b3ed/cache")
elseif(DEFINED ENV{XDG_CACHE_HOME} AND NOT "$ENV{XDG_CACHE_HOME}" STREQUAL "")
  set(_b3ed_cache "$ENV{XDG_CACHE_HOME}/b3ed")
elseif(DEFINED ENV{HOME})
  set(_b3ed_cache "$ENV{HOME}/.cache/b3ed")
else()
  set(_b3ed_cache "${PROJECT_BINARY_DIR}")
endif()
set(B3ED_DOWNLOAD_DIR "${_b3ed_cache}/downloads" CACHE PATH "Shared cache of dependency archives (checked by SHA-256)")

# ---- ccache (и для зависимостей: они собираются в том же дереве)
if(B3ED_CCACHE AND NOT CMAKE_CXX_COMPILER_LAUNCHER AND NOT CMAKE_C_COMPILER_LAUNCHER)
  find_program(B3ED_CCACHE_PROGRAM ccache)
  if(B3ED_CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER "${B3ED_CCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${B3ED_CCACHE_PROGRAM}")
    message(STATUS "b3ed: ccache ${B3ED_CCACHE_PROGRAM}")
  endif()
endif()

# ---- лимит параллельных линковок
if(B3ED_LINK_JOBS GREATER 0)
  set_property(GLOBAL APPEND PROPERTY JOB_POOLS b3ed_link=${B3ED_LINK_JOBS})
  set(CMAKE_JOB_POOL_LINK b3ed_link)
endif()
