# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_plugins STATIC manifest.cpp runtime.cpp service.cpp effects.cpp)
target_link_libraries(b3ed_plugins PUBLIC b3ed_core b3ed_platform PRIVATE b3ed_lua)
b3ed_set_warnings(b3ed_plugins)
