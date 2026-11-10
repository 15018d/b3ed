# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_terminal STATIC model.cpp session.cpp)
target_link_libraries(b3ed_terminal PUBLIC b3ed_core b3ed_platform PRIVATE b3ed_vterm)
b3ed_set_warnings(b3ed_terminal)
