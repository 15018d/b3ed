# SPDX-License-Identifier: GPL-3.0-or-later
# Окно и ввод (SDL3). Отдельно от b3ed_platform: тесты и CLI не тянут SDL.
add_library(b3ed_window STATIC window_sdl.cpp)
target_link_libraries(b3ed_window PUBLIC b3ed_core PRIVATE SDL3::SDL3-static)
b3ed_set_warnings(b3ed_window)
