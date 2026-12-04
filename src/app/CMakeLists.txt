# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(b3ed main.cpp)
target_link_libraries(b3ed PRIVATE b3ed_core b3ed_workspace b3ed_config b3ed_plugins)
if(B3ED_BUILD_GUI)
  target_sources(b3ed PRIVATE gui_app.cpp editor_app.cpp app_commands.cpp app_completion.cpp app_files.cpp app_find.cpp app_find_state.cpp app_navigation.cpp app_theme.cpp theme_service.cpp icon_fonts.cpp app_plugins.cpp
                              app_session.cpp app_settings.cpp app_saving.cpp app_reading.cpp app_views.cpp app_plugin_ui.cpp app_plugin_owners.cpp app_plugin_menus.cpp app_plugin_completions.cpp app_plugin_panels.cpp app_plugin_decorations.cpp main_layout.cpp)
  target_link_libraries(b3ed PRIVATE b3ed_window b3ed_render b3ed_ui)
  target_compile_definitions(b3ed PRIVATE B3ED_HAS_GUI=1)
endif()
b3ed_link_sanitizer_support(b3ed)
b3ed_set_warnings(b3ed)

if(WIN32)
  target_link_options(b3ed PRIVATE -municode)
endif()

if(B3ED_BUILD_GUI)
  if(B3ED_WITH_TOOLS)
    target_sources(b3ed PRIVATE app_code_actions.cpp app_formatting.cpp app_project_replace.cpp app_git.cpp app_lsp.cpp app_lsp_navigation.cpp app_symbols.cpp app_rename.cpp app_workspace_edits.cpp app_terminal.cpp app_project.cpp)
    target_link_libraries(b3ed PRIVATE b3ed_syntax b3ed_lsp b3ed_plugin_languages)
  endif()
endif()
