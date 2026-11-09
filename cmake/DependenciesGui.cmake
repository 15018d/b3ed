# SPDX-License-Identifier: GPL-3.0-or-later
# Зависимости GUI: окно/ввод (SDL3), растеризация шрифтов (FreeType), шейпинг (HarfBuzz).
# Каждая — архив релиза с зафиксированным SHA-256; проверка подписей описана в
# docs/THIRD_PARTY.md. Заголовки подключаются как SYSTEM: наши -W* на них не действуют.
include(FetchContent)

# ---------------------------------------------------------------- SDL3 (Zlib)
set(SDL_SHARED        OFF CACHE BOOL "" FORCE)
set(SDL_STATIC        ON  CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY  OFF CACHE BOOL "" FORCE)
set(SDL_TESTS         OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES      OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL       OFF CACHE BOOL "" FORCE)
# Только нужные подсистемы: окна + OpenGL, системные диалоги. Остальное — лишний
# код и лишние системные зависимости.
set(SDL_VIDEO         ON  CACHE BOOL "" FORCE)
set(SDL_DIALOG        ON  CACHE BOOL "" FORCE)
set(SDL_POWER         ON  CACHE BOOL "" FORCE)
set(SDL_X11_XTEST     OFF CACHE BOOL "" FORCE)  # эмуляция ввода X11 — не нужна
foreach(_sub AUDIO GPU RENDER CAMERA JOYSTICK HAPTIC HIDAPI SENSOR TRAY)
  set(SDL_${_sub} OFF CACHE BOOL "" FORCE)
endforeach()
FetchContent_Declare(SDL3
  URL      https://github.com/libsdl-org/SDL/releases/download/release-3.4.18/SDL3-3.4.18.tar.gz
  URL_HASH SHA256=9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3
  DOWNLOAD_DIR "${B3ED_DOWNLOAD_DIR}" DOWNLOAD_NAME SDL3-3.4.18.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SYSTEM)
FetchContent_MakeAvailable(SDL3)

# ---------------------------------------------------------------- FreeType (FTL / GPLv2)
# Только растеризация: сжатые шрифты (zlib/bzip2/brotli) и PNG-глифы пока не нужны.
# TODO: цветные эмодзи (CBDT/sbix) потребуют FT_DISABLE_PNG=OFF + libpng.
set(FT_DISABLE_ZLIB     ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2    ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG      ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI   ON CACHE BOOL "" FORCE)
FetchContent_Declare(freetype
  URL      https://download.savannah.gnu.org/releases/freetype/freetype-2.15.0.tar.xz
  URL_HASH SHA256=93cd47eb719c325107f2d3cf087d06299e944c3b48a40b55537302304dea1dd5
  DOWNLOAD_DIR "${B3ED_DOWNLOAD_DIR}" DOWNLOAD_NAME freetype-2.15.0.tar.xz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SYSTEM)
FetchContent_MakeAvailable(freetype)

# ---------------------------------------------------------------- HarfBuzz (MIT)
# Шейпинг через собственные OpenType-функции HarfBuzz (без hb-ft): FreeType нужен
# только для растеризации.
set(HB_HAVE_FREETYPE  OFF CACHE BOOL "" FORCE)
set(HB_BUILD_UTILS    OFF CACHE BOOL "" FORCE)
set(HB_BUILD_SUBSET   OFF CACHE BOOL "" FORCE)
set(HB_BUILD_RASTER   OFF CACHE BOOL "" FORCE)
set(HB_BUILD_VECTOR   OFF CACHE BOOL "" FORCE)
set(HB_BUILD_GPU      OFF CACHE BOOL "" FORCE)
FetchContent_Declare(harfbuzz
  URL      https://github.com/harfbuzz/harfbuzz/releases/download/14.6.0/harfbuzz-14.6.0.tar.xz
  URL_HASH SHA256=d07a007327277708a2a73ae437887cdbaf282937f6d03ca5467723e9099af586
  DOWNLOAD_DIR "${B3ED_DOWNLOAD_DIR}" DOWNLOAD_NAME harfbuzz-14.6.0.tar.xz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SYSTEM)
FetchContent_MakeAvailable(harfbuzz)

foreach(_dir ${sdl3_SOURCE_DIR} ${freetype_SOURCE_DIR} ${harfbuzz_SOURCE_DIR})
  set_property(DIRECTORY ${_dir} PROPERTY EXCLUDE_FROM_ALL TRUE)
endforeach()

# ---------------------------------------------------------------- fontconfig (системная, Linux)
# Поиск шрифтов по имени ("monospace") — так, как это делает остальной рабочий стол.
if(UNIX AND NOT APPLE)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
endif()
