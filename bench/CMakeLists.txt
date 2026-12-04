# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(b3ed_json_bench json_bench.cpp)
target_link_libraries(b3ed_json_bench PRIVATE b3ed_core)
b3ed_set_warnings(b3ed_json_bench)

add_executable(b3ed_bench piece_tree_bench.cpp)
target_link_libraries(b3ed_bench PRIVATE b3ed_core)
b3ed_set_warnings(b3ed_bench)

add_executable(b3ed_editing_bench editing_bench.cpp)
target_link_libraries(b3ed_editing_bench PRIVATE b3ed_core)
b3ed_set_warnings(b3ed_editing_bench)

add_executable(b3ed_search_bench search_bench.cpp)
target_link_libraries(b3ed_search_bench PRIVATE b3ed_core)
b3ed_set_warnings(b3ed_search_bench)

add_executable(b3ed_file_bench file_bench.cpp)
target_link_libraries(b3ed_file_bench PRIVATE b3ed_workspace)
b3ed_set_warnings(b3ed_file_bench)

if(B3ED_WITH_TOOLS)
add_executable(b3ed_background_bench background_bench.cpp)
target_link_libraries(b3ed_background_bench PRIVATE b3ed_syntax tree_sitter)
b3ed_set_warnings(b3ed_background_bench)
b3ed_link_sanitizer_support(b3ed_background_bench)
endif()

if(B3ED_BUILD_GUI)
  add_executable(b3ed_keymap_bench keymap_bench.cpp)
  target_link_libraries(b3ed_keymap_bench PRIVATE b3ed_ui)
  b3ed_set_warnings(b3ed_keymap_bench)
endif()
