# SPDX-License-Identifier: GPL-3.0-or-later
# UI: логика и отрисовка виджетов. Логика (контроллер, раскладка, кеймап) не зависит
# от GPU — тестируется без окна; FontMeasurer и отрисовка используют b3ed_render.
add_library(b3ed_ui STATIC
  file_icons.cpp
  file_icon_painter.cpp
  color_theme.cpp
  completion_popup.cpp
  contexts.cpp
  editor_commands.cpp
  editor_controller.cpp
  editor_settings.cpp
  editor_snippets.cpp
  editor_group.cpp
  editor_view.cpp
  editor_widget.cpp
  find_panel.cpp
  form_panel.cpp
  font_measurer.cpp
  info_popup.cpp
  keymap.cpp
  menu.cpp
  output_panel.cpp
  document_view.cpp
  path_picker.cpp
  quick_panel.cpp
  settings_dialog.cpp
  status_bar.cpp
  splitter.cpp
  split_layout.cpp
  tab_bar.cpp
  text_layout.cpp
  widget.cpp
  wrap_map.cpp
)
target_link_libraries(b3ed_ui PUBLIC b3ed_core b3ed_render b3ed_commands b3ed_config b3ed_workspace)
# Кеймап по умолчанию — обычный JSON в репозитории, встроенный в бинарник.
if(B3ED_WITH_TOOLS)
  b3ed_embed_text(b3ed_ui development_default_keybindings.json default_keybindings)
  b3ed_embed_text(b3ed_ui development_default_menu.json default_menu)
else()
  b3ed_embed_text(b3ed_ui default_keybindings.json default_keybindings)
  b3ed_embed_text(b3ed_ui default_menu.json default_menu)
endif()
b3ed_set_warnings(b3ed_ui)

foreach(id dark light dracula one-dark nord catppuccin-mocha catppuccin-latte)
  string(REPLACE "-" "_" symbol "${id}")
  b3ed_embed_text(b3ed_ui "themes/${id}.json" "${symbol}_color_theme")
endforeach()

b3ed_embed_text(b3ed_ui themes/file_icons.json file_icon_theme)
b3ed_embed_text(b3ed_ui "${PROJECT_SOURCE_DIR}/resources/fonts/FONT-AWESOME-LICENSE.txt" icon_font_license)
b3ed_embed_binary(b3ed_ui resources/fonts/fontawesome-free-6.7.2-solid.ttf icon_font
  af19d135d3a935b3ebfbd80320716ffe1202052c5f68dc2c5f1abc57005ac605)

if(B3ED_WITH_TOOLS)
  target_sources(b3ed_ui PRIVATE editor_language_edit.cpp terminal_view.cpp tree_view.cpp)
  target_link_libraries(b3ed_ui PUBLIC b3ed_terminal)
endif()
