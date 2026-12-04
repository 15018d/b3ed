# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_platform STATIC
  fs_common.cpp checked_write.cpp background_process.cpp owned_process.cpp http.cpp)
if(WIN32)
  target_sources(b3ed_platform PRIVATE windows.cpp fs_windows.cpp content_digest_windows.cpp
    process_windows.cpp file_watcher_windows.cpp)
  target_link_libraries(b3ed_platform PRIVATE bcrypt shell32 ole32 uuid)
else()
  target_sources(b3ed_platform PRIVATE fs_posix.cpp file_read_posix.cpp content_digest.cpp
    process_posix.cpp file_watcher_inotify.cpp)
  target_link_libraries(b3ed_platform PRIVATE OpenSSL::Crypto)
endif()
target_link_libraries(b3ed_platform PRIVATE CURL::libcurl)
find_package(Threads REQUIRED)
target_link_libraries(b3ed_platform PUBLIC b3ed_core Threads::Threads)
b3ed_set_warnings(b3ed_platform)

if(B3ED_WITH_TOOLS)
  if(WIN32)
    target_sources(b3ed_platform PRIVATE pty_windows.cpp)
  else()
    target_sources(b3ed_platform PRIVATE pty_posix.cpp)
    target_link_libraries(b3ed_platform PRIVATE util)
  endif()
endif()
