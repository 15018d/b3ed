# SPDX-License-Identifier: GPL-3.0-or-later
# Окно и ввод (SDL3). Отдельно от b3ed_platform: тесты и CLI не тянут SDL.
add_library(b3ed_window STATIC window_sdl.cpp)
b3ed_embed_binary(b3ed_window resources/app/png/256.png application_icon
  10e2808d7c8ebdc7f72b8c709f6cafec380a777202883b9220f4c1b5fd24a590)
target_link_libraries(b3ed_window PUBLIC b3ed_core PRIVATE SDL3::SDL3-static)
b3ed_set_warnings(b3ed_window)
