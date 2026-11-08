# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(b3ed_tests
  main.cpp
  core/log_test.cpp
  core/piece_tree_test.cpp
  core/result_test.cpp
  core/utf8_test.cpp
)
target_link_libraries(b3ed_tests PRIVATE b3ed_core doctest::doctest)
b3ed_set_warnings(b3ed_tests)
add_test(NAME b3ed_tests COMMAND b3ed_tests)
