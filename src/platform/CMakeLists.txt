# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_platform STATIC fs_common.cpp)
if(WIN32)
  target_sources(b3ed_platform PRIVATE fs_win32.cpp process_win32.cpp)
  target_link_libraries(b3ed_platform PRIVATE shell32)  # корзина: SHFileOperationW
else()
  target_sources(b3ed_platform PRIVATE fs_posix.cpp process_posix.cpp)
endif()
# Слежение за файлами: inotify на Linux; иначе — заглушка (проверка при возврате фокуса).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(b3ed_platform PRIVATE file_watcher_inotify.cpp)
else()
  target_sources(b3ed_platform PRIVATE file_watcher_none.cpp)
endif()
find_package(Threads REQUIRED)
target_link_libraries(b3ed_platform PUBLIC b3ed_core Threads::Threads)
b3ed_set_warnings(b3ed_platform)
