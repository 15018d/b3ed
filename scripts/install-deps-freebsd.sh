#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Системные пакеты FreeBSD. Исходники библиотек редактора уже в third_party/archives.
# OpenSSL 3 и libutil входят в базовую систему; GCC даёт полную библиотеку C++20.
set -eu
if [ "$(uname -s)" != FreeBSD ]; then
    echo 'This script requires FreeBSD.' >&2
    exit 1
fi
if [ "$(id -u)" -ne 0 ]; then
    echo 'Run this script as root: sh scripts/install-deps-freebsd.sh' >&2
    exit 1
fi
pkg install -y \
    gcc14 cmake-core ninja git-lite pkgconf ccache python3 bash ripgrep ca_root_nss \
    libX11 libXext libXrandr libXcursor libXfixes libXi libXScrnSaver libxkbcommon \
    dbus ibus wayland wayland-protocols libdecor mesa-libs fontconfig \
    xorg-vfbserver xauth libXtst desktop-file-utils dejavu
printf '%s\n' 'Configure from a regular user account: env CC=gcc14 CXX=g++14 cmake --preset release -DB3ED_WERROR=ON'
