// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Команды уровня приложения (не конкретного редактора): имена и заголовки.
// Обработчики регистрирует приложение; список здесь — чтобы кеймап, меню и палитру
// по умолчанию можно было проверить тестами без запуска GUI.

#define B3ED_APP_COMMANDS(X)                                                                       \
    X(PluginsReload, "plugins.reload", "Plugins: Reload")                                         \
    X(PluginsCancelTasks, "plugins.cancel_tasks", "Plugins: Cancel Tasks")                         \
    X(PluginsLog, "plugins.show_log", "Plugins: Show Log")                                        \
    X(PluginsShowPanel, "plugins.show_panel", "Plugins: Show Panel...")                            \
    X(PluginsHidePanel, "plugins.hide_panel", "Plugins: Hide Panel")                               \
    X(PluginsClosePanel, "plugins.close_panel", "Plugins: Close Panel")                            \
    X(PluginsFormNext, "plugins.form_next", "Plugin Form: Next Control")                            \
    X(PluginsFormPrevious, "plugins.form_previous", "Plugin Form: Previous Control")                \
    X(PluginsFormAccept, "plugins.form_accept", "Plugin Form: Activate")                            \
    X(PluginsFormEditor, "plugins.form_editor", "Plugin Form: Back to Editor")                      \
    X(PluginsViewPrevious, "plugins.view_previous", "Document View: Previous Item") \
    X(PluginsViewNext, "plugins.view_next", "Document View: Next Item") \
    X(PluginsViewActivate, "plugins.view_activate", "Document View: Go to Source") \
    X(PluginsViewFocusNext, "plugins.view_focus_next", "Document View: Switch Focus") \
    X(PluginsViewPageUp, "plugins.view_page_up", "Document View: Page Up") \
    X(PluginsViewPageDown, "plugins.view_page_down", "Document View: Page Down") \
    X(PluginsViewStart, "plugins.view_start", "Document View: Go to Start") \
    X(PluginsViewEnd, "plugins.view_end", "Document View: Go to End") \
    X(PluginsViewCopy, "plugins.view_copy", "Document View: Copy") \
    X(PluginsViewSelectAll, "plugins.view_select_all", "Document View: Select All") \
    /* файлы */                                                                                    \
    X(WelcomeNext, "welcome.next", "Welcome: Next Action")                                           \
    X(WelcomePrevious, "welcome.previous", "Welcome: Previous Action")                               \
    X(WelcomeActivate, "welcome.activate", "Welcome: Activate Action")                               \
    X(NewFile, "app.new_file", "New File")                                                         \
    X(OpenFile, "app.open_file", "Open File...")                                                   \
    X(OpenFolder, "app.open_folder", "Open Folder...")                                             \
    X(GotoFile, "app.goto_file", "Go to File...")                                                  \
    X(GotoLine, "app.goto_line", "Go to Line...")                                                  \
    X(GotoSymbol, "app.goto_symbol", "Go to Symbol...")                                            \
    X(NavigateBack, "app.navigate_back", "Navigate Back")                                          \
    X(NavigateForward, "app.navigate_forward", "Navigate Forward")                                 \
    X(CancelTabDrag, "app.cancel_tab_drag", "Cancel Tab Drag")                                     \
    X(CancelNavigation, "app.cancel_navigation", "Cancel Navigation")                              \
    X(RevertFile, "app.revert_file", "Revert File")                                                \
    X(CompareWithDisk, "app.compare_with_disk", "File: Compare with Disk")                          \
    X(SetSyntax, "app.set_syntax", "Set Syntax...")                                                \
    X(SetLineEnding, "app.set_line_ending", "Set Line Ending...")                                  \
    X(CloseFolder, "app.close_folder", "Close Folder")                                             \
    X(Save, "app.save", "Save")                                                                    \
    X(SaveAs, "app.save_as", "Save As...")                                                         \
    X(SaveAll, "app.save_all", "Save All")                                                         \
    X(ToggleAutoSave, "app.toggle_auto_save", "Toggle Auto Save")                                  \
    X(CloseFile, "app.close_file", "Close File")                                                   \
    X(CloseAll, "app.close_all", "Close All Files")                                                \
    X(ReopenClosed, "app.reopen_closed_file", "Reopen Closed File")                                \
    X(Quit, "app.quit", "Quit")                                                                    \
    /* терминал */                                                                                 \
    X(TerminalToggle, "terminal.toggle", "Toggle Terminal")                                        \
    X(TerminalFocus, "terminal.focus", "Focus Terminal")                                           \
    X(TerminalEditor, "terminal.focus_editor", "Focus Editor")                                     \
    X(TerminalClose, "terminal.close", "Close Terminal")                                           \
    X(TerminalRestart, "terminal.restart", "Restart Terminal")                                     \
    X(TerminalCopy, "terminal.copy", "Terminal: Copy Selection")                                   \
    X(TerminalPaste, "terminal.paste", "Terminal: Paste")                                          \
    X(TerminalSelectAll, "terminal.select_all", "Terminal: Select All")                            \
    X(TerminalClear, "terminal.clear_history", "Terminal: Clear Scrollback")                       \
    X(TerminalScrollUp, "terminal.scroll_up", "Terminal: Scroll Up")                               \
    X(TerminalScrollDown, "terminal.scroll_down", "Terminal: Scroll Down")                         \
    /* поиск */                                                                                    \
    X(FindShow, "find.show", "Find...")                                                            \
    X(FindShowSelection, "find.show_in_selection", "Find in Selection...") \
    X(FindToggleSelection, "find.toggle_selection", "Find: Toggle In Selection") \
    X(FindHistoryPrevious, "find.history_previous", "Find: Previous History Entry") \
    X(FindHistoryNext, "find.history_next", "Find: Next History Entry") \
    X(FindClearHistory, "find.clear_history", "Find: Clear History") \
    X(FindShowReplace, "find.show_replace", "Replace...")                                          \
    X(FindShowInFiles, "find.show_in_files", "Find in Files...")                                   \
    X(FindNext, "find.next", "Find Next")                                                          \
    X(FindPrevious, "find.previous", "Find Previous")                                              \
    X(FindAll, "find.all", "Find All (Select All Matches)")                                        \
    X(FindReplaceNext, "find.replace_next", "Replace Next")                                        \
    X(FindReplaceAll, "find.replace_all", "Replace All")                                           \
    X(FindReplaceFiles, "find.show_replace_in_files", "Replace in Files...") \
    X(FindToggleReplacement, "find.toggle_replacement", "Toggle File or Match in Preview") \
    X(FindApplyReplacements, "find.apply_replacements", "Apply Selected Project Replacements") \
    X(FindRunInFiles, "find.run_in_files", "Find in Files: Search")                                \
    X(FindToggleRegex, "find.toggle_regex", "Find: Toggle Regular Expression")                     \
    X(FindToggleCase, "find.toggle_case", "Find: Toggle Case Sensitive")                           \
    X(FindToggleWord, "find.toggle_whole_word", "Find: Toggle Whole Word")                         \
    X(FindNextField, "find.next_field", "Find: Next Field")                                        \
    X(FindPreviousField, "find.previous_field", "Find: Previous Field")                            \
    X(FindClose, "find.close", "Find: Close Panel")                                                \
    X(FindGotoResult, "find.goto_result", "Go to Search Result")                                   \
    X(FindNextResult, "find.next_result", "Next Search Result")                                    \
    X(FindPreviousResult, "find.previous_result", "Previous Search Result")                        \
    /* вкладки */                                                                                  \
    X(NextFile, "app.next_file", "Next Tab")                                                       \
    X(PreviousFile, "app.previous_file", "Previous Tab")                                           \
    X(SelectFile, "app.select_file", "Go to Tab")                                                  \
    /* вид */                                                                                      \
    X(CommandPalette, "app.command_palette", "Show Command Palette")                               \
    X(ToggleSidebar, "app.toggle_sidebar", "Toggle Side Bar")                                      \
    X(FocusSidebar, "app.focus_sidebar", "Focus Side Bar")                                         \
    X(RefreshFolder, "app.refresh_folder", "Refresh Folder")                                       \
    X(RevealInSidebar, "app.reveal_in_sidebar", "Reveal in Side Bar")                              \
    X(ToggleMenuBar, "app.toggle_menu_bar", "Toggle Menu Bar")                                     \
    X(SplitRight, "app.split_right", "Split Right")                                                \
    X(SplitDown, "app.split_down", "Split Down")                                                   \
    X(FocusGroup, "app.focus_group", "Focus Group")                                                \
    X(MoveToGroup, "app.move_file_to_group", "Move File to Group")                                 \
    X(JoinGroups, "app.join_groups", "Close All Splits")                                           \
    X(EqualizeGroups, "app.equalize_groups", "Reset Split Sizes")                                  \
    X(OpenMenu, "app.open_menu", "Open Menu")                                                      \
    X(ZoomIn, "app.zoom_in", "Zoom In")                                                            \
    X(ZoomOut, "app.zoom_out", "Zoom Out")                                                         \
    X(ZoomReset, "app.zoom_reset", "Reset Zoom")                                                   \
    /* настройки */                                                                                \
    X(SelectIconTheme, "app.select_icon_theme", "Preferences: File Icon Theme")                       \
    X(OpenIconTheme, "app.open_icon_theme", "Preferences: File Icon Theme File")                       \
    X(OpenIconFontLicense, "app.open_icon_font_license", "Preferences: File Icon Font License")         \
    X(SelectColorTheme, "app.select_color_theme", "Preferences: Color Theme")                       \
    X(OpenColorTheme, "app.open_color_theme", "Preferences: Color Theme File")                       \
    X(OpenSettings, "app.open_settings", "Preferences: Settings")                                  \
    X(OpenSettingsFile, "app.open_settings_file", "Preferences: Edit Settings File")                \
    X(SettingsNext, "settings.next", "Next Setting")                                               \
    X(SettingsSearch, "settings.search", "Search Settings")                                       \
    X(SettingsModified, "settings.modified", "Show Modified Settings")                            \
    X(SettingsOpenChoices, "settings.open_choices", "Choose Setting Value")                         \
    X(SettingsPrevious, "settings.previous", "Previous Setting")                                   \
    X(SettingsNextCategory, "settings.next_category", "Next Settings Category")                    \
    X(SettingsPreviousCategory, "settings.previous_category", "Previous Settings Category")        \
    X(SettingsReset, "settings.reset", "Use Default Setting")                                      \
    X(OpenDefaultSettings, "app.open_default_settings", "Preferences: Default Settings")           \
    X(OpenProjectSettings, "app.open_project_settings", "Preferences: Project Settings")           \
    X(OpenKeybindings, "app.open_keybindings", "Preferences: Key Bindings")                        \
    X(OpenDefaultKeybindings, "app.open_default_keybindings", "Preferences: Default Key Bindings") \
    X(OpenMenuFile, "app.open_menu_file", "Preferences: Menu")                                     \
    X(ReloadConfig, "app.reload_config", "Reload Settings and Key Bindings")                       \
    X(About, "app.about", "About b3ed")                                                            \
    /* оверлеи: палитра, диалоги, меню (активны, пока оверлей открыт) */                           \
    X(OverlayNext, "overlay.select_next", "Overlay: Select Next")                                  \
    X(OverlayPrevious, "overlay.select_previous", "Overlay: Select Previous")                      \
    X(OverlayPageDown, "overlay.page_down", "Overlay: Page Down")                                  \
    X(OverlayPageUp, "overlay.page_up", "Overlay: Page Up")                                        \
    X(OverlayAccept, "overlay.accept", "Overlay: Accept")                                          \
    X(OverlayComplete, "overlay.complete", "Overlay: Complete")                                    \
    X(OverlayCancel, "overlay.cancel", "Overlay: Close")                                           \
    X(MenuNext, "menu.next", "Menu: Next Menu")                                                    \
    X(MenuPrevious, "menu.previous", "Menu: Previous Menu")                                        \
    /* файлы и каталоги: строка дерева (команда из дерева), иначе файл активной вкладки */         \
    X(FileNewFile, "file.new_file", "File: New File Here...")                                      \
    X(FileNewFolder, "file.new_folder", "File: New Folder...")                                     \
    X(FileRename, "file.rename", "File: Rename / Move...")                                         \
    X(FileDuplicate, "file.duplicate", "File: Duplicate...")                                       \
    X(FileDelete, "file.delete", "File: Move to Trash...")                                         \
    X(FileCopyPath, "file.copy_path", "File: Copy Path")                                           \
    X(FileCopyRelativePath, "file.copy_relative_path", "File: Copy Relative Path")                 \
    X(FileFindInFolder, "file.find_in_folder", "File: Find in Folder...")                          \
    X(SidebarContextMenu, "sidebar.context_menu", "Side Bar: Context Menu")                        \
    /* языковые серверы */                                                                         \
    X(LspGotoDefinition, "lsp.goto_definition", "Go to Definition")                                \
    X(LspFindReferences, "lsp.find_references", "Find References")                                 \
    X(LspFormatDocument, "lsp.format_document", "Format Document")                                 \
    X(LspFormatSelection, "lsp.format_selection", "Format Selection")                              \
    X(LspCancelFormatting, "lsp.cancel_formatting", "Cancel Formatting")                           \
    X(LspCodeActions, "lsp.code_actions", "Code Actions...")                                       \
    X(LspOrganizeImports, "lsp.organize_imports", "Organize Imports...")                           \
    X(LspRename, "lsp.rename", "Rename Symbol...")                                                 \
    X(LspHover, "lsp.hover", "Show Hover")                                                         \
    X(LspNextDiagnostic, "lsp.next_diagnostic", "Next Problem")                                    \
    X(LspPreviousDiagnostic, "lsp.previous_diagnostic", "Previous Problem")                        \
    X(CompletionTrigger, "completion.trigger", "Trigger Completion")                               \
    X(CompletionNext, "completion.next", "Completion: Next")                                       \
    X(CompletionPrevious, "completion.previous", "Completion: Previous")                           \
    X(CompletionPageDown, "completion.page_down", "Completion: Page Down")                         \
    X(CompletionPageUp, "completion.page_up", "Completion: Page Up")                               \
    X(CompletionAccept, "completion.accept", "Completion: Accept")                                 \
    X(CompletionClose, "completion.close", "Completion: Close")                                    \
    X(SignatureShow, "signature.show", "Show Parameter Hints")                                     \
    X(SignatureClose, "signature.close", "Parameter Hints: Close")                                 \
    X(LspRestart, "lsp.restart", "LSP: Restart Language Servers")                                  \
    X(LspShowLog, "lsp.show_log", "LSP: Show Language Server Log")                                 \
    /* git */                                                                                      \
    X(GitNextChange, "git.next_change", "Git: Next Change")                                        \
    X(GitPreviousChange, "git.previous_change", "Git: Previous Change")                            \
    X(GitRevertChange, "git.revert_change", "Git: Revert Change")                                  \
    X(GitBlameFile, "git.blame_file", "Git: Blame File")                                           \
    X(GitRefresh, "git.refresh", "Git: Refresh")                                                   \
    /* боковая панель (активны, пока она в фокусе) */                                              \
    X(SidebarNext, "sidebar.select_next", "Side Bar: Select Next")                                 \
    X(SidebarPrevious, "sidebar.select_previous", "Side Bar: Select Previous")                     \
    X(SidebarPageDown, "sidebar.page_down", "Side Bar: Page Down")                                 \
    X(SidebarPageUp, "sidebar.page_up", "Side Bar: Page Up")                                       \
    X(SidebarFirst, "sidebar.select_first", "Side Bar: Select First")                              \
    X(SidebarLast, "sidebar.select_last", "Side Bar: Select Last")                                 \
    X(SidebarExpand, "sidebar.expand", "Side Bar: Expand")                                         \
    X(SidebarCollapse, "sidebar.collapse", "Side Bar: Collapse")                                   \
    X(SidebarOpen, "sidebar.open", "Side Bar: Open")                                               \
    X(SidebarFocusEditor, "sidebar.focus_editor", "Side Bar: Back to Editor")

#include <array>
#include <string_view>

namespace b3ed::ui {

// Ключи состояния окна для "context" в кеймапе и "checkbox" в меню (StateContext
// приложения). Единый список: приложение при старте проверяет, что все заданы, а тесты
// проверяют встроенные кеймап и меню против него.
inline constexpr std::array<std::string_view, 29> kAppStateKeys{
    "tab_dragging",
    "overlay_visible",      "overlay_name",       "sidebar_visible",      "sidebar_has_focus", "editor_has_focus",
    "welcome_has_focus",
    "folder_open",          "find_panel_visible", "find_panel_has_focus", "find_panel_field",
    "find_panel_mode",      "find_in_selection", "find_regex",         "find_case_sensitive",  "find_whole_word",
    "view_is_find_results", "replace_preview_active", "completion_visible", "completion_active",    "signature_help_visible",
    "terminal_has_focus",   "terminal_visible",   "navigation_pending",   "formatting_pending",
    "plugin_panel_visible", "plugin_panel_has_focus", "plugin_form_has_focus", "plugin_document_view_has_focus",
};

}  // namespace b3ed::ui
