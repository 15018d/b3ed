# SPDX-License-Identifier: GPL-3.0-or-later
add_library(b3ed_plugins STATIC manifest.cpp menus.cpp document_view.cpp completions.cpp features.cpp selections.cpp settings.cpp runtime.cpp service.cpp effects.cpp quick_pick.cpp panels.cpp decorations.cpp tasks.cpp file_io.cpp file_write.cpp process_io.cpp http_io.cpp)
target_link_libraries(b3ed_plugins PUBLIC b3ed_core b3ed_platform b3ed_config PRIVATE b3ed_lua)
b3ed_set_warnings(b3ed_plugins)
if(B3ED_WITH_TOOLS)
add_library(b3ed_plugin_languages STATIC languages.cpp language_service.cpp)
target_link_libraries(b3ed_plugin_languages PUBLIC b3ed_plugins b3ed_syntax)
b3ed_set_warnings(b3ed_plugin_languages)
endif()
