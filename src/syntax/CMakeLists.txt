# SPDX-License-Identifier: GPL-3.0-or-later
# Подсветка синтаксиса: языки (грамматики tree-sitter + запросы) и фоновый разбор.
# Без UI: раскраска отдаётся через core/text_style (TextStyler).
add_library(b3ed_syntax STATIC highlighter.cpp embedded.cpp language.cpp symbols.cpp builtin_resources.cpp)
target_link_libraries(b3ed_syntax PUBLIC b3ed_core b3ed_platform b3ed_workspace b3ed_packages
  PRIVATE tree_sitter tree_sitter_c tree_sitter_cpp tree_sitter_python
          tree_sitter_json tree_sitter_bash tree_sitter_go tree_sitter_make tree_sitter_markdown tree_sitter_markdown_inline tree_sitter_java tree_sitter_xml)
# Запросы подсветки — прямо из репозиториев грамматик.
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_c_DIR}/queries/highlights.scm query_c_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_cpp_DIR}/queries/highlights.scm query_cpp_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_python_DIR}/queries/highlights.scm query_python_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_json_DIR}/queries/highlights.scm query_json_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_bash_DIR}/queries/highlights.scm query_bash_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_go_DIR}/queries/highlights.scm query_go_highlights)
b3ed_set_warnings(b3ed_syntax)

b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/make/highlights.scm" query_make_highlights)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/markdown/highlights.scm" query_markdown_highlights)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/markdown/inline.scm" query_markdown_inline_highlights)

b3ed_embed_text(b3ed_syntax "${B3ED_GRAMMAR_java_DIR}/queries/highlights.scm" query_java_highlights)
b3ed_embed_text(b3ed_syntax "${B3ED_GRAMMAR_xml_DIR}/../queries/xml/highlights.scm" query_xml_highlights)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/java/highlights.scm" query_java_overrides)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/xml/highlights.scm" query_xml_overrides)

# Запросы навигации по символам встроенных языков.
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/c-cpp/c_symbols.scm" query_c_symbols)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/c-cpp/cpp_symbols.scm" query_cpp_symbols)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/python/symbols.scm" query_python_symbols)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/go/symbols.scm" query_go_symbols)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/bash/symbols.scm" query_bash_symbols)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/java/symbols.scm" query_java_symbols)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/xml/symbols.scm" query_xml_symbols)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/markdown/symbols.scm" query_markdown_symbols)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/make/symbols.scm" query_make_symbols)
b3ed_embed_text(b3ed_syntax "${PROJECT_SOURCE_DIR}/resources/packages/json/symbols.scm" query_json_symbols)
