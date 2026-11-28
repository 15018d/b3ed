# SPDX-License-Identifier: GPL-3.0-or-later
# Рендер: OpenGL, шрифты (FreeType + HarfBuzz), атлас глифов.
add_library(b3ed_render STATIC
  gl.cpp
  png.cpp
  renderer.cpp
  text/font.cpp
  text/font_set.cpp
  text/glyph_cache.cpp
)
if(WIN32)
  target_sources(b3ed_render PRIVATE text/font_locator_windows.cpp)
  target_link_libraries(b3ed_render PRIVATE dwrite)
else()
  target_sources(b3ed_render PRIVATE text/font_locator_fontconfig.cpp)
  target_link_libraries(b3ed_render PRIVATE PkgConfig::FONTCONFIG)
endif()
target_link_libraries(b3ed_render PUBLIC b3ed_core PRIVATE b3ed_platform freetype harfbuzz)
b3ed_set_warnings(b3ed_render)
