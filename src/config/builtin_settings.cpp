// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Встроенная схема настроек: единый источник правды о ключах, типах, значениях по
// умолчанию и описаниях. Имена — как в Sublime Text, где такая настройка есть.

#include "config/settings.hpp"

namespace b3ed::config {

const SettingsSchema& builtin_schema() {
    static const SettingsSchema schema = [] {
        SettingsSchema s;
        s.add({.key = "plugins", .default_value = true,
               .description = "Load Lua extensions from plugins/*/plugin.json next to your user settings. User settings only.",
               .user_only = true,
        });
        s.add({.key = "disabled_plugins", .default_value = json::Array{},
               .description = "Ids of Lua extensions to disable. Dependents are disabled too. User settings only.",
               .user_only = true,
        });
        s.add({.key = "plugin_settings", .default_value = json::Object{},
               .description = "Plugin settings by plugin id. Values merge across user, project and language layers.",
               .per_language = true, .notify_layers = true,
        });
        s.add({.key = "color_theme", .default_value = "dark",
               .description = "Color theme: dark, light, plugin:<id>/<theme>, or a JSON path relative to your settings directory.\n"
                              "Custom themes in themes/*.json appear in Preferences > Color Theme. User settings only.",
               .user_only = true});
        s.add({.key = "icon_theme", .default_value = "builtin",
               .description = "Project tree file icons: builtin, none, plugin:<id>/<theme>, or a JSON path relative to your settings directory.\n"
                              "Custom themes in icon_themes/*.json appear in Preferences > File Icon Theme. User settings only.",
               .user_only = true});
        s.add({.key = "icon_theme_overrides", .default_value = json::Object{},
               .description = "User overrides on top of the selected icon theme: fonts, icons and file/folder rules.\n"
                              "Font paths in overrides are relative to your settings directory. Ignored when icon_theme is none.",
               .user_only = true});
        // ---- шрифт и отображение
        s.add({.key = "font_face",
               .default_value = "monospace",
               .description = "Font family[:bold|italic] or a path to a font file."});
        s.add({.key = "font_size",
               .default_value = 15.0,
               .description = "Font size in logical pixels (multiplied by the display scale).",
               .min = 4,
               .max = 200});
        s.add({.key = "text_contrast",
               .default_value = 0.35,
               .description = "Thicken light text on dark backgrounds: 0 = linear coverage.",
               .min = 0,
               .max = 1});
        s.add({.key = "word_wrap",
               .default_value = false,
               .description = "Wrap long lines to the width of the view (toggle: Alt+Z).",
               .per_language = true});
        s.add({.key = "draw_white_space",
               .default_value = "none",
               .description = "Show spaces as dots and tabs as arrows: none, selection or all.\n"
                              "Toggle for the current view with the Toggle Whitespace command.",
               .choices = {"none", "selection", "all"},
               .per_language = true});
        s.add({.key = "scroll_past_end",
               .default_value = true,
               .description = "Allow scrolling so that the last line can be at the top of the view.",
               .per_language = true});
        s.add({.key = "scroll_margin",
               .default_value = 3,
               .description = "Lines of context kept above and below the caret while scrolling.",
               .min = 0,
               .max = 50,
               .per_language = true});
        s.add({.key = "caret_blink",
               .default_value = true,
               .description = "Blink the caret (it stops blinking after 30 s of inactivity)."});

        // ---- терминал: программы — только из пользовательских настроек
        s.add({.key = "terminal_shell", .default_value = json::Array{},
               .description = "Terminal shell argv. Empty: $SHELL or /bin/sh on Linux; %COMSPEC% on Windows.\n"
                              "Only user settings may configure programs; applies to the next terminal session.",
               .user_only = true});
        s.add({.key = "terminal_scrollback", .default_value = 2000,
               .description = "Terminal scrollback lines (also limited to 2 million cells). Applies to the next session.",
               .min = 0, .max = 10000});
        s.add({.key = "terminal_height", .default_value = 260,
               .description = "Initial terminal panel height in logical pixels. Drag its top border to resize.",
               .min = 80, .max = 1000});

        // ---- отступы
        s.add({.key = "tab_size",
               .default_value = 4,
               .description = "Width of a tab and of one indentation level, in columns.",
               .min = 1,
               .max = 16,
               .per_language = true});
        s.add({.key = "translate_tabs_to_spaces",
               .default_value = true,
               .description = "Insert spaces when Tab is pressed.\nIgnored for a file when detect_indentation finds tabs in it.",
               .per_language = true});
        s.add({.key = "detect_indentation",
               .default_value = true,
               .description = "Guess tab_size and tabs/spaces from the contents of each file.",
               .per_language = true});
        s.add({.key = "auto_indent",
               .default_value = true,
               .description = "Keep the indentation of the current line when pressing Enter.",
               .per_language = true});
        s.add({.key = "smart_backspace",
               .default_value = true,
               .description = "Backspace in leading whitespace deletes to the previous indentation stop.\n"
                              "Disable to delete one character at a time.",
               .per_language = true,
        });

        s.add({.key = "auto_match_enabled",
               .default_value = true,
               .description = "Automatically close (), [] and {} when typing; wrap selections, skip generated\n"
                              "closing brackets and delete empty generated pairs with Backspace.\n"
                              "In XML, typing > also closes a start tag when its closing tag is absent.",
               .per_language = true,
        });
        s.add({.key = "smart_indent",
               .default_value = true,
               .description = "Use the language package's indentation rules for Enter and typed closing brackets or XML tags.\n"
                              "Requires auto_indent; literal inserts and paste keep their text.",
               .per_language = true,
        });
        s.add({.key = "indent_brackets",
               .default_value = true,
               .description = "Enter between adjacent matching brackets or XML tags inserts an indented line\n"
                              "and puts the closing bracket on its own line. Requires auto_indent.",
               .per_language = true,
        });

        // ---- файлы
        s.add({.key = "auto_save",
               .default_value = "off",
               .description = "Save files automatically: \"off\", \"after_delay\" (auto_save_delay ms after the last\n"
                              "edit), \"on_focus_change\" (the editor loses focus) or \"on_window_change\".\n"
                              "Never overwrites a file changed on disk by another program. Toggle: \"Toggle Auto Save\".",
               .choices = {"off", "after_delay", "on_focus_change", "on_window_change"}});
        s.add({.key = "auto_save_delay",
               .default_value = 1000,
               .description = R"(Delay in milliseconds for "auto_save": "after_delay".)",
               .min = 100,
               .max = 600000});
        s.add({.key = "file_dialogs",
               .default_value = "native",
               .description = "Open/Save dialogs: \"native\" (system dialog; falls back to the built-in one when\n"
                              "unavailable) or \"builtin\" (keyboard-driven path picker inside the window).",
               .choices = {"native", "builtin"}});
        s.add({.key = "git",
               .default_value = true,
               .description = "Use the installed git command: changed lines in the gutter, blame of the current line in\n"
                              "the status bar, file status colors in the side bar. Read-only: b3ed never changes the repository."});
        s.add({.key = "git_diff_base",
               .default_value = "index",
               .description = "Gutter changes are against \"index\" (staged version, like Sublime Text) or \"head\" (last commit).",
               .choices = {"index", "head"}});
        s.add({.key = "git_blame_status_bar",
               .default_value = true,
               .description = "Show the author, date and commit message of the current line in the status bar."});
        s.add({.key = "lsp",
               .default_value = true,
               .description = "Start language servers for diagnostics, go to definition and hover — built-in ones\n"
                              "(clangd, pyright, gopls, ...) when they are installed (found in PATH)."});
        s.add({.key = "auto_complete",
               .default_value = true,
               .description = "Show completions from the language server while typing (Ctrl+Space always shows them)."});
        s.add({.key = "signature_help",
               .default_value = true,
               .description = "Show parameter hints after typing \"(\" or \",\" in a call (Ctrl+Shift+Space shows them)."});
        s.add({.key = "lsp_servers",
               .default_value = json::Object{},
               .description = "Language servers in addition to or instead of the built-in ones: { \"clangd\": { \"command\":\n"
                              "[\"clangd\", \"--background-index\"] }, \"pyright\": false, \"zls\": { \"command\": [\"zls\"],\n"
                              "\"languages\": [\"zig\"], \"root_markers\": [\"build.zig\"] } }. User settings only.",
               .user_only = true});
        s.add({.key = "hot_exit",
               .default_value = true,
               .description = "Keep unsaved changes (including untitled files) across restarts: quitting does not\n"
                              "ask about them, they are restored in the next session."});
        s.add({.key = "remember_open_files",
               .default_value = true,
               .description = "Restore the open folder, files, splits, cursors and scroll positions at startup.\n"
                              "Files with unsaved changes are restored with hot_exit even when this is off."});

        // ---- подсветка синтаксиса
        s.add({.key = "syntax_highlighting",
               .default_value = true,
               .description = "Highlight syntax (tree-sitter grammars, parsed in the background)."});
        s.add({.key = "file_associations",
               .default_value = json::Object{},
               .description = "File name patterns to languages, e.g. { \"*.h\": \"cpp\", \"*.conf\": \"bash\" }.\n"
                              "Language ids are declared by language packages (View > Set Syntax); \"plain\" — no highlighting.",});

        // ---- проект и интерфейс
        s.add({.key = "folder_exclude_patterns",
               .default_value = json::Array{".git", ".svn", ".hg", "CVS", ".Trash", ".Trash-*"},
               .description = "Folders hidden in the side bar and the built-in dialogs ('*' and '?' wildcards)."});
        s.add({.key = "file_exclude_patterns",
               .default_value = json::Array{"*.o", "*.obj", "*.a", "*.lib", "*.so", "*.dll", "*.dylib", "*.exe",
                                            "*.pdb", "*.pyc", "*.pyo", "*.class", ".DS_Store", "desktop.ini"},
               .description = "Files hidden in the side bar and the built-in dialogs ('*' and '?' wildcards)."});
        s.add({.key = "menu_bar",
               .default_value = true,
               .description = "Show the menu bar (toggle: View > Toggle Menu Bar; Alt+F etc. open menus anyway)."});
        s.add({.key = "sidebar_width",
               .default_value = 260,
               .description = "Initial width of the side bar in logical pixels (drag its edge to resize).",
               .min = 80,
               .max = 2000});
        return s;
    }();
    return schema;
}

}  // namespace b3ed::config
