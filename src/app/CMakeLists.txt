# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(b3ed main.cpp)
target_link_libraries(b3ed PRIVATE b3ed_core b3ed_workspace b3ed_config b3ed_plugins)
if(B3ED_BUILD_GUI)
  target_sources(b3ed PRIVATE gui_app.cpp editor_app.cpp app_commands.cpp app_code_actions.cpp app_completion.cpp app_formatting.cpp app_files.cpp app_find.cpp app_git.cpp app_lsp.cpp app_lsp_navigation.cpp app_navigation.cpp app_rename.cpp app_workspace_edits.cpp app_terminal.cpp app_theme.cpp theme_service.cpp icon_fonts.cpp app_plugins.cpp
                              app_project.cpp app_session.cpp app_settings.cpp app_views.cpp app_plugin_ui.cpp app_plugin_panels.cpp app_plugin_decorations.cpp main_layout.cpp)
  target_link_libraries(b3ed PRIVATE b3ed_window b3ed_render b3ed_ui b3ed_syntax b3ed_lsp b3ed_plugin_languages)
  target_compile_definitions(b3ed PRIVATE B3ED_HAS_GUI=1)
  if(WIN32)
    configure_file("${PROJECT_SOURCE_DIR}/src/platform/window/app_icon.rc.in" app_icon.rc @ONLY)
    target_sources(b3ed PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc")
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc" PROPERTIES
      OBJECT_DEPENDS "${PROJECT_SOURCE_DIR}/resources/app/b3ed.ico")
  elseif(UNIX AND NOT APPLE)
    # Только интеграция рабочего стола; исполняемый файл должен быть доступен в PATH.
    include(GNUInstallDirs)
    install(FILES "${PROJECT_SOURCE_DIR}/resources/app/org.b3ed.editor.desktop"
      DESTINATION "${CMAKE_INSTALL_DATADIR}/applications" COMPONENT DesktopIntegration)
    install(FILES "${PROJECT_SOURCE_DIR}/resources/app/b3ed.svg"
      DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
      RENAME org.b3ed.editor.svg COMPONENT DesktopIntegration)
    foreach(size 16 24 32 48 64 128 256 512)
      install(FILES "${PROJECT_SOURCE_DIR}/resources/app/png/${size}.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps"
        RENAME org.b3ed.editor.png COMPONENT DesktopIntegration)
    endforeach()
  endif()
endif()
b3ed_link_sanitizer_support(b3ed)
b3ed_set_warnings(b3ed)
