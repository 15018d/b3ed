# SPDX-License-Identifier: GPL-3.0-or-later
# Кросс-сборка под Windows x64 с Linux (MinGW-w64, posix-потоки — нужны для std::thread).
# Ubuntu/Debian: apt install g++-mingw-w64-x86-64-posix (компиляторы с суффиксом -posix);
# Arch: pacman -S mingw-w64-gcc (posix-потоки — по умолчанию, без суффикса).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(B3ED_MINGW_PREFIX x86_64-w64-mingw32)
find_program(B3ED_MINGW_CXX NAMES ${B3ED_MINGW_PREFIX}-g++-posix ${B3ED_MINGW_PREFIX}-g++ REQUIRED)
find_program(B3ED_MINGW_CC NAMES ${B3ED_MINGW_PREFIX}-gcc-posix ${B3ED_MINGW_PREFIX}-gcc REQUIRED)
set(CMAKE_C_COMPILER   ${B3ED_MINGW_CC})
set(CMAKE_CXX_COMPILER ${B3ED_MINGW_CXX})
set(CMAKE_RC_COMPILER  ${B3ED_MINGW_PREFIX}-windres)

set(CMAKE_FIND_ROOT_PATH /usr/${B3ED_MINGW_PREFIX})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

# Статически линкуем рантайм, чтобы .exe запускался без DLL от MinGW.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
