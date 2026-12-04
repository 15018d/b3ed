# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_core STATIC
  completion.cpp
  assert.cpp
  auto_pairs.cpp
  case_fold.cpp
  line_diff.cpp
  document.cpp
  find.cpp
  text_style.cpp
  editing.cpp
  encoding.cpp
  find_scope.cpp
  fuzzy.cpp
  grapheme.cpp
  history.cpp
  indent.cpp
  json.cpp
  line_endings.cpp
  log.cpp
  piece_tree.cpp
  regex.cpp
  replace.cpp
  search.cpp
  selection.cpp
  snippet.cpp
  snippet_session.cpp
  snippet_transform.cpp
  text_nav.cpp
  text_position.cpp
  utf8.cpp
)
target_include_directories(b3ed_core PUBLIC ${PROJECT_SOURCE_DIR}/src)
# PCRE2 — деталь реализации (regex.cpp): наружу не торчит ни один его заголовок.
target_link_libraries(b3ed_core PRIVATE pcre2-8-static)
target_compile_definitions(b3ed_core PUBLIC B3ED_VERSION="${PROJECT_VERSION}")
b3ed_set_warnings(b3ed_core)

if(B3ED_WITH_TOOLS)
  target_sources(b3ed_core PRIVATE comments.cpp markdown_edit.cpp syntax_indent.cpp xml_edit.cpp)
endif()
