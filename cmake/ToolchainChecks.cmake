# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Проверяем библиотеку C++, а не только версию компилятора: libc++ базовой
# FreeBSD может ещё не содержать floating-point from_chars и std::jthread.
include(CheckCXXSourceCompiles)
find_package(Threads REQUIRED)
set(CMAKE_REQUIRED_LIBRARIES Threads::Threads)
check_cxx_source_compiles([=[
#include <charconv>
#include <format>
#include <thread>
int main() {
  double value = 0;
  const char text[] = "1.25";
  const auto result = std::from_chars(text, text + 4, value);
  std::jthread worker([](const std::stop_token&) {});
  return result.ec != std::errc{} || std::format("{}", value).empty();
}
]=] B3ED_CXX20_LIBRARY_SUPPORTED)
unset(CMAKE_REQUIRED_LIBRARIES)
if(NOT B3ED_CXX20_LIBRARY_SUPPORTED)
  message(FATAL_ERROR
    "b3ed needs a C++20 standard library with std::jthread, std::format and floating-point std::from_chars. "
    "Use GCC 13+ or a recent complete libc++. On FreeBSD, install gcc14 and configure a fresh build directory "
    "with CC=gcc14 CXX=g++14 (see docs/FREEBSD.md).")
endif()
