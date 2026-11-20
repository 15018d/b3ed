#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Системные пакеты для сборки на Arch Linux.
# Библиотеки самого редактора (SDL3, FreeType, HarfBuzz, Lua, ...) подтягиваются
# через CMake FetchContent; здесь тулчейн, TLS и системные заголовки для SDL.
set -euo pipefail

# -Syu: в Arch частичные обновления не поддерживаются, ставим поверх актуальной системы.
# clang-tidy, run-clang-tidy и clang-format входят в пакет clang.
sudo pacman -Syu --needed --noconfirm \
  base-devel gcc clang gdb \
  cmake ninja git pkgconf ccache \
  libx11 libxext libxrandr libxcursor libxfixes libxi libxss libxkbcommon \
  dbus ibus \
  wayland wayland-protocols libdecor \
  mesa fontconfig openssl ca-certificates \
  xorg-server-xvfb xorg-xauth python \
  mingw-w64-gcc  # кросс-сборка под Windows: cmake --preset mingw
