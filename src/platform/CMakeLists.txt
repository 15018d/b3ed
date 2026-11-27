# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_platform STATIC
  fs_common.cpp fs_posix.cpp file_read_posix.cpp checked_write.cpp content_digest.cpp
  background_process.cpp owned_process.cpp process_posix.cpp pty_posix.cpp
  http.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
  target_sources(b3ed_platform PRIVATE file_watcher_kqueue.cpp)
else()
  target_sources(b3ed_platform PRIVATE file_watcher_inotify.cpp)
endif()
target_link_libraries(b3ed_platform PRIVATE CURL::libcurl)
target_link_libraries(b3ed_platform PRIVATE OpenSSL::Crypto)
find_library(B3ED_UTIL_LIBRARY util)
if(B3ED_UTIL_LIBRARY)
  target_link_libraries(b3ed_platform PRIVATE ${B3ED_UTIL_LIBRARY})
endif()
find_package(Threads REQUIRED)
target_link_libraries(b3ed_platform PUBLIC b3ed_core Threads::Threads)
b3ed_set_warnings(b3ed_platform)
