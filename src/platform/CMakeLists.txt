# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_platform STATIC fs_common.cpp)
if(WIN32)
  target_sources(b3ed_platform PRIVATE fs_win32.cpp)
else()
  target_sources(b3ed_platform PRIVATE fs_posix.cpp)
endif()
target_link_libraries(b3ed_platform PUBLIC b3ed_core)
b3ed_set_warnings(b3ed_platform)
