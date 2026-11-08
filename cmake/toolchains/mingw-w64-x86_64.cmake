# SPDX-License-Identifier: GPL-3.0-or-later
# Кросс-сборка под Windows x64 с Linux (MinGW-w64, posix-потоки — нужны для std::thread).
# Ubuntu/Debian: apt install g++-mingw-w64-x86-64-posix
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(B3ED_MINGW_PREFIX x86_64-w64-mingw32)
set(CMAKE_C_COMPILER   ${B3ED_MINGW_PREFIX}-gcc-posix)
set(CMAKE_CXX_COMPILER ${B3ED_MINGW_PREFIX}-g++-posix)
set(CMAKE_RC_COMPILER  ${B3ED_MINGW_PREFIX}-windres)

set(CMAKE_FIND_ROOT_PATH /usr/${B3ED_MINGW_PREFIX})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

# Статически линкуем рантайм, чтобы .exe запускался без DLL от MinGW.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
