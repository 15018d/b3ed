# SPDX-License-Identifier: GPL-3.0-or-later
# Подсветка синтаксиса: языки (грамматики tree-sitter + запросы) и фоновый разбор.
# Без UI: раскраска отдаётся через core/text_style (TextStyler).
add_library(b3ed_syntax STATIC highlighter.cpp language.cpp builtin_resources.cpp)
target_link_libraries(b3ed_syntax PUBLIC b3ed_core b3ed_platform b3ed_workspace b3ed_packages
  PRIVATE tree_sitter tree_sitter_c tree_sitter_cpp tree_sitter_python tree_sitter_javascript
          tree_sitter_json tree_sitter_rust tree_sitter_bash tree_sitter_go
          tree_sitter_typescript tree_sitter_tsx)
# Запросы подсветки — прямо из репозиториев грамматик.
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_c_DIR}/queries/highlights.scm query_c_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_cpp_DIR}/queries/highlights.scm query_cpp_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_python_DIR}/queries/highlights.scm query_python_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_javascript_DIR}/queries/highlights.scm query_javascript_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_javascript_DIR}/queries/highlights-jsx.scm query_javascript_jsx)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_javascript_DIR}/queries/highlights-params.scm query_javascript_params)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_json_DIR}/queries/highlights.scm query_json_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_rust_DIR}/queries/highlights.scm query_rust_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_bash_DIR}/queries/highlights.scm query_bash_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_go_DIR}/queries/highlights.scm query_go_highlights)
b3ed_embed_text(b3ed_syntax ${B3ED_GRAMMAR_typescript_DIR}/queries/highlights.scm query_typescript_highlights)
b3ed_set_warnings(b3ed_syntax)
