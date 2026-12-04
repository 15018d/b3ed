# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# SDL 3.4.18: переход с SSD на libdecor может повторно вызвать ShowWindow во время
# первого показа. Освобождаем предыдущий frame callback перед заменой указателя.
# Собираем отдельную копию; распакованный исходник и архив сохраняются.
get_target_property(sdl_sources SDL3-static SOURCES)
set(sdl_window_source "${sdl3_SOURCE_DIR}/src/video/wayland/SDL_waylandwindow.c")
list(FIND sdl_sources "${sdl_window_source}" sdl_window_index)
if(sdl_window_index GREATER_EQUAL 0)
  file(READ "${sdl_window_source}" sdl_window)
  set(old [=[        // Fire a callback when the compositor wants a new frame.
        data->surface_frame_callback = wl_surface_frame(data->surface);]=])
  set(new [=[        // Fire a callback when the compositor wants a new frame.
        if (data->surface_frame_callback) {
            wl_callback_destroy(data->surface_frame_callback);
        }
        data->surface_frame_callback = wl_surface_frame(data->surface);]=])
  string(FIND "${sdl_window}" "${old}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "SDL Wayland window changed: review frame callback replacement patch")
  endif()
  string(REPLACE "${old}" "${new}" sdl_window "${sdl_window}")
  string(PREPEND sdl_window "/* Локальное исправление b3ed: замена Wayland frame callback без утечки. */\n")
  set(patched "${CMAKE_CURRENT_BINARY_DIR}/sdl3-patched/SDL_waylandwindow.c")
  file(CONFIGURE OUTPUT "${patched}" CONTENT "@sdl_window@" @ONLY)
  list(REMOVE_AT sdl_sources ${sdl_window_index})
  list(APPEND sdl_sources "${patched}")
  set_property(TARGET SDL3-static PROPERTY SOURCES "${sdl_sources}")
  set_source_files_properties("${patched}" TARGET_DIRECTORY SDL3-static
    PROPERTIES INCLUDE_DIRECTORIES "${sdl3_SOURCE_DIR}/src/video/wayland")
endif()
