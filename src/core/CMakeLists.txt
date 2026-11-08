# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_core STATIC
  assert.cpp
  document.cpp
  encoding.cpp
  history.cpp
  line_endings.cpp
  log.cpp
  piece_tree.cpp
  text_position.cpp
  utf8.cpp
)
target_include_directories(b3ed_core PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(b3ed_core PUBLIC B3ED_VERSION="${PROJECT_VERSION}")
b3ed_set_warnings(b3ed_core)
