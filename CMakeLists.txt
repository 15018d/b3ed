# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.25)
project(b3ed VERSION 0.0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(B3ED_BUILD_TESTS "Build unit tests" ON)
option(B3ED_SANITIZE   "Enable ASan + UBSan (GCC/Clang)" OFF)
option(B3ED_WERROR     "Treat compiler warnings as errors (used in CI)" OFF)

include(cmake/Warnings.cmake)
include(cmake/Dependencies.cmake)

add_subdirectory(src/core)
add_subdirectory(src/platform)
add_subdirectory(src/workspace)
add_subdirectory(src/app)

if(B3ED_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

option(B3ED_BUILD_BENCH "Build benchmarks" ON)
if(B3ED_BUILD_BENCH)
  add_subdirectory(bench)
endif()
