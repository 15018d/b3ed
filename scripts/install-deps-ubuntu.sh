#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Системные пакеты для сборки на Ubuntu/Debian.
# Библиотеки самого редактора (SDL3, FreeType, HarfBuzz, Lua, ...) подтягиваются
# через CMake FetchContent; здесь тулчейн, TLS и системные заголовки для SDL.
set -euo pipefail

sudo apt-get update
sudo apt-get install -y \
  build-essential g++ clang clang-format clang-tidy gdb \
  cmake ninja-build git pkg-config ccache libssl-dev ca-certificates \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxkbcommon-dev \
  libdbus-1-dev libibus-1.0-dev \
  libwayland-dev wayland-protocols libdecor-0-dev \
  libgl-dev libegl-dev libfontconfig-dev \
  xvfb xauth python3 \
  g++-mingw-w64-x86-64-posix  # кросс-сборка под Windows: cmake --preset mingw
