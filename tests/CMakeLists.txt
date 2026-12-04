# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(b3ed_tests
  main.cpp
  commands/registry_test.cpp
  config/settings_file_test.cpp
  config/settings_test.cpp
  core/completion_test.cpp
  core/document_test.cpp
  core/load_cancellation_test.cpp
  core/auto_pairs_test.cpp
  core/editing_test.cpp
  core/encoding_test.cpp
  core/line_endings_test.cpp
  core/find_test.cpp
  core/search_history_test.cpp
  core/fuzzy_test.cpp
  core/grapheme_test.cpp
  core/indent_test.cpp
  core/syntax_indent_test.cpp
  core/xml_edit_test.cpp
  core/json_test.cpp
  core/line_diff_test.cpp
  core/log_test.cpp
  core/operation_slot_test.cpp
  core/piece_tree_test.cpp
  core/regex_test.cpp
  core/result_test.cpp
  core/search_test.cpp
  core/selection_test.cpp
  core/snippet_test.cpp
  core/signal_test.cpp
  core/text_nav_test.cpp
  core/text_position_test.cpp
  core/utf8_test.cpp
  lsp/code_actions_test.cpp
  lsp/formatting_test.cpp
  lsp/lsp_test.cpp
  lsp/locations_test.cpp
  lsp/workspace_edit_test.cpp
  packages/registry_test.cpp
  plugins/plugins_test.cpp
  plugins/json_test.cpp
  plugins/features_test.cpp
  plugins/selections_test.cpp
  plugins/languages_test.cpp
  plugins/quick_pick_test.cpp
  plugins/panels_test.cpp
  plugins/forms_test.cpp
  plugins/markdown_test.cpp
  plugins/menus_test.cpp
  plugins/decorations_test.cpp
  plugins/tasks_test.cpp
  plugins/file_io_test.cpp
  plugins/notes_test.cpp
  plugins/http_io_test.cpp
  plugins/process_io_test.cpp
  plugins/settings_test.cpp
  platform/file_watcher_test.cpp
  platform/checked_write_test.cpp
  platform/fs_test.cpp
  platform/process_test.cpp
  platform/owned_process_test.cpp
  syntax/highlighter_test.cpp
  syntax/symbols_test.cpp
  terminal/model_test.cpp
  terminal/session_test.cpp
  workspace/auto_save_test.cpp
  workspace/buffer_test.cpp
  workspace/file_verifier_test.cpp
  workspace/file_saver_test.cpp
  workspace/file_reader_test.cpp
  workspace/edit_batch_test.cpp
  workspace/file_index_test.cpp
  workspace/ignore_files_test.cpp
  workspace/project_search_test.cpp
  workspace/project_tree_test.cpp
  workspace/session_test.cpp
  workspace/session_restorer_test.cpp
  workspace/document_search_test.cpp
  workspace/document_file_test.cpp
  workspace/file_ops_test.cpp
  workspace/git_test.cpp
  workspace/navigation_history_test.cpp
)
if(NOT B3ED_WITH_TOOLS)
  get_target_property(_b3ed_base_test_sources b3ed_tests SOURCES)
  list(FILTER _b3ed_base_test_sources EXCLUDE REGEX "^(lsp|syntax|terminal|packages)/")
  list(REMOVE_ITEM _b3ed_base_test_sources
    core/syntax_indent_test.cpp core/xml_edit_test.cpp plugins/languages_test.cpp
    workspace/file_index_test.cpp workspace/ignore_files_test.cpp
    workspace/project_search_test.cpp workspace/project_tree_test.cpp workspace/git_test.cpp)
  set_property(TARGET b3ed_tests PROPERTY SOURCES "${_b3ed_base_test_sources}")
endif()
target_link_libraries(b3ed_tests PRIVATE b3ed_core b3ed_commands b3ed_platform b3ed_workspace b3ed_config b3ed_plugins doctest::doctest)
if(B3ED_WITH_TOOLS)
  target_link_libraries(b3ed_tests PRIVATE b3ed_terminal b3ed_syntax b3ed_lsp b3ed_plugin_languages tree_sitter)
endif()
b3ed_set_warnings(b3ed_tests)
b3ed_link_sanitizer_support(b3ed_tests)
add_test(NAME b3ed_tests COMMAND b3ed_tests)
target_include_directories(b3ed_tests PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_definitions(b3ed_tests PRIVATE B3ED_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
# Проверяем независимость fixture от __FILE__ даже без ccache с base_dir.
# Диагностические имена остаются относительными; данные ищутся через source_path.
target_compile_options(b3ed_tests PRIVATE "-fmacro-prefix-map=${PROJECT_SOURCE_DIR}/=../../")
b3ed_embed_text(b3ed_tests "${PROJECT_SOURCE_DIR}/tools/lua/b3ed.lua" "lua_api_definitions")
if(WIN32)
  # Эти сценарии проверяют POSIX shell, права Unix и LD_PRELOAD. Эквиваленты
  # системных операций Windows находятся в platform/windows_test.cpp.
  get_target_property(_b3ed_test_sources b3ed_tests SOURCES)
  list(REMOVE_ITEM _b3ed_test_sources platform/fs_test.cpp platform/process_test.cpp
    platform/owned_process_test.cpp terminal/session_test.cpp)
  set_property(TARGET b3ed_tests PROPERTY SOURCES "${_b3ed_test_sources}")
  target_sources(b3ed_tests PRIVATE platform/windows_test.cpp)
  target_link_options(b3ed_tests PRIVATE -municode)
else()
  add_library(b3ed_http_resolver_shim SHARED platform/http_resolver_shim.cpp)
  target_link_libraries(b3ed_http_resolver_shim PRIVATE ${CMAKE_DL_LIBS})
  add_dependencies(b3ed_tests b3ed_http_resolver_shim)
  target_compile_definitions(b3ed_tests PRIVATE B3ED_HTTP_RESOLVER_SHIM="$<TARGET_FILE:b3ed_http_resolver_shim>")
endif()
if(B3ED_BUILD_GUI)
  target_sources(b3ed_tests PRIVATE
    render/font_test.cpp
    render/png_test.cpp
    ../src/app/theme_service.cpp
    ../src/app/icon_fonts.cpp
    ui/color_theme_test.cpp
    ui/file_icons_test.cpp
    ui/completion_popup_test.cpp
    ui/document_view_test.cpp
    ui/contexts_test.cpp
    ui/editor_controller_test.cpp
    ui/editor_settings_test.cpp
    ui/font_measurer_test.cpp
    ui/keymap_layout_test.cpp
    ui/keymap_index_test.cpp
    ui/menu_test.cpp
    ui/path_picker_test.cpp
    ui/quick_panel_test.cpp
    ui/settings_dialog_test.cpp
    ui/split_layout_test.cpp
    ui/widget_test.cpp
    ui/wrap_map_test.cpp)
  target_link_libraries(b3ed_tests PRIVATE b3ed_render b3ed_ui)
endif()
