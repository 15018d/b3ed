# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(b3ed main.cpp)
target_link_libraries(b3ed PRIVATE b3ed_core)
b3ed_set_warnings(b3ed)
