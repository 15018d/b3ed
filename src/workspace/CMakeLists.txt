# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_workspace STATIC auto_save.cpp document_file.cpp)
target_link_libraries(b3ed_workspace PUBLIC b3ed_core b3ed_platform)
b3ed_set_warnings(b3ed_workspace)
