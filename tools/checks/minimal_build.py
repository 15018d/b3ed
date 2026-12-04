#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Проверка состава стандартной сборки: исходники, зависимости, настройки и клавиши."""
import argparse
import json
from pathlib import Path
import re
import subprocess

from installation import cache_values


def check(build):
    build = build.resolve()
    cache = cache_values(build)
    assert cache.get("B3ED_WITH_TOOLS", "OFF").upper() in ("OFF", "NO", "FALSE", "0", ""), \
        "Expected the standard editor build"
    commands = json.loads((build / "compile_commands.json").read_text())
    source = Path(cache["CMAKE_HOME_DIRECTORY"])
    excluded = {"src/core/comments.cpp", "src/core/syntax_indent.cpp", "src/core/xml_edit.cpp",
                "src/core/markdown_edit.cpp", "src/ui/editor_language_edit.cpp",
                "src/ui/terminal_view.cpp", "src/ui/tree_view.cpp",
                "src/platform/pty_posix.cpp", "src/platform/pty_windows.cpp",
                "src/plugins/languages.cpp", "src/plugins/language_service.cpp"}
    excluded.update("src/workspace/" + name + ".cpp" for name in
                    ("file_index", "git", "ignore_files", "project_search", "project_tree"))
    excluded.update("src/app/app_" + name + ".cpp" for name in
                    ("code_actions", "formatting", "project_replace", "git", "lsp", "lsp_navigation",
                     "symbols", "rename", "workspace_edits", "terminal", "project"))
    for command in commands:
        path = Path(command["file"])
        if path.is_relative_to(source):
            relative = path.relative_to(source).as_posix()
            assert relative not in excluded, relative
            assert not relative.startswith(("src/lsp/", "src/syntax/", "src/terminal/", "src/packages/")), relative
        assert not any(name in str(path) for name in ("tree_sitter", "tree-sitter", "vterm")), path
    graph = (build / "build.ninja").read_text()
    for name in ("libb3ed_syntax", "libb3ed_lsp", "libb3ed_terminal", "libb3ed_packages",
                 "libb3ed_plugin_languages", "libtree_sitter", "libvterm"):
        assert name not in graph, name
    print("ok   minimal_source_and_dependency_graph", flush=True)
    system = next(build.glob("CMakeFiles/*/CMakeSystem.cmake")).read_text()
    windows = 'set(CMAKE_SYSTEM_NAME "Windows")' in system
    binary = build / "src/app" / ("b3ed.exe" if windows else "b3ed")
    # Кросс-сборку проверяет граф; исполняемые проверки выполняются на целевой ОС.
    if re.search(r'set\(CMAKE_CROSSCOMPILING "?TRUE"?\)', system):
        return
    settings = subprocess.check_output([binary, "--print-default-settings"], text=True)
    for key in ("syntax_highlighting", "file_associations", "lsp", "lsp_servers", "git", "git_diff_base",
                "terminal_shell", "terminal_height", "sidebar_width", "respect_gitignore",
                "auto_match_enabled", "indent_brackets", "smart_indent", "menu_project", "menu_code"):
        assert f'"{key}"' not in settings, key
    if cache.get("B3ED_BUILD_GUI", "ON").upper() in ("ON", "YES", "TRUE", "1"):
        bindings = subprocess.check_output([binary, "--print-default-keybindings"], text=True)
        values = json.loads("\n".join(line for line in bindings.splitlines() if not line.startswith("//")))
        for binding in values:
            name = binding.get("command", "")
            assert not name.startswith(("lsp.", "git.", "terminal.", "sidebar.", "file.", "signature.")), name
            assert name not in ("app.open_folder", "app.close_folder", "app.goto_symbol", "app.set_syntax", "find.show_in_files"), name
        result = subprocess.run([binary, str(source)], capture_output=True, text=True, timeout=10)
        assert result.returncode == 2 and "directory" in result.stderr, result
    print("ok   minimal_defaults_and_commands", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path)
    check(parser.parse_args().build_dir)


if __name__ == "__main__":
    main()
