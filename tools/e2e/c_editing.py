#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""C editing without LSP: package metadata, indentation, macros, literals and Undo."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

here = Path(__file__).resolve().parent
if not os.environ.get("B3ED_E2E_IN_XVFB"):
    os.execvp(sys.executable, [sys.executable, str(here.parent / "checks/xvfb.py"),
                             sys.executable, __file__, *sys.argv[1:]])
os.environ.pop("WAYLAND_DISPLAY", None)
os.environ["SDL_VIDEO_DRIVER"] = "x11"
binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/debug/src/app/b3ed").resolve()


def keys(*steps):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)


with tempfile.TemporaryDirectory(prefix="b3ed-c-editing-") as temporary:
    root = Path(temporary)
    config = root / "config/b3ed"
    config.mkdir(parents=True)
    (config / "settings.json").write_text(json.dumps({
        "hot_exit": False, "caret_blink": False, "lsp": False, "git": False, "plugins": False,
        "tab_size": 8, "auto_complete": False, "file_dialogs": "builtin",
        "smart_indent": True, "auto_match_enabled": True, "indent_brackets": True}))
    project = root / "project"
    (project / ".b3ed").mkdir(parents=True)
    (project / ".b3ed/settings.json").write_text('{"[c]":{"tab_size":2}}')
    macro = "#define APPLY(x) " + chr(92) + "\n  do { " + chr(92)
    cases = [
        ("function", "int main(void) {", ("Return", "text:return 0;"),
         "int main(void) {\n  return 0;"),
        ("continuation", "int result = calculate(", ("Return", "text:arg);"),
         "int result = calculate(\n  arg);"),
        ("callback", "int (*callback)(int,", ("Return", "text:int);"),
         "int (*callback)(int,\n  int);"),
        ("string", 'const char *s = "{";', ("Return", "text:x"),
         'const char *s = "{";\nx'),
        ("character", "char c = '{';", ("Return", "text:x"), "char c = '{';\nx"),
        ("block_comment", "/*\n  if (x) {", ("Return", "text:x"), "/*\n  if (x) {\n  x"),
        ("macro", macro, ("Return", "text:x"), macro + "\n  x"),
        ("spliced_comment", "// explanation \\\n{", ("Return", "text:x"), "// explanation \\\n{\nx"),
    ]
    for name, initial, _, _ in cases:
        (project / (name + ".c")).write_text(initial)
    extras = {"closer.c": "  if (ready) {\n        ",
              "tabs.c": "\tif (ready) {\n\t\t", "pair.c": "struct State {  };",
              "comments.c": "  α();\n    β();\nlast();\n"}
    for name, text in extras.items():
        (project / name).write_text(text)
    env = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"),
               XDG_STATE_HOME=str(root / "state"), XDG_DATA_HOME=str(root / "data"))
    log_path = root / "editor.log"

    def open_file(name):
        keys("ctrl+p", "text:" + name, "sleep:0.2", "Return", "sleep:0.2")

    def expect(name, expected):
        keys("ctrl+s")
        deadline = time.monotonic() + 5
        while (project / name).read_text() != expected:
            assert time.monotonic() < deadline, (name, (project / name).read_text(), expected)
            time.sleep(.025)

    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(project), str(project / "function.c")],
                                  env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            for name, initial, steps, expected in cases:
                open_file(name + ".c")
                keys("ctrl+End", *steps)
                expect(name + ".c", expected)
                print("ok   c_editing_" + name, flush=True)
            for name, expected in (("closer.c", "  if (ready) {\n  }"),
                                   ("tabs.c", "\tif (ready) {\n\t}")):
                open_file(name)
                keys("ctrl+End", "text:}")
                expect(name, expected)
                keys("ctrl+z")
                expect(name, extras[name])
                print("ok   c_editing_closer_and_undo_" + name, flush=True)
            open_file("pair.c")
            keys("ctrl+Home", *(["Right"] * len("struct State {")), "Return", "text:int value;")
            expect("pair.c", "struct State {\n  int value;\n};")
            print("ok   c_editing_struct_pair_expansion", flush=True)
            open_file("comments.c")
            keys("ctrl+Home", "ctrl+alt+Down", "ctrl+slash")
            commented = "  // α();\n    // β();\nlast();\n"
            expect("comments.c", commented)
            keys("ctrl+z")
            expect("comments.c", extras["comments.c"])
            keys("ctrl+shift+z")
            expect("comments.c", commented)
            keys("Escape", "ctrl+q")
            assert editor.wait(timeout=8) == 0
            diagnostics = log_path.read_text()
            assert "Sanitizer" not in diagnostics and "runtime error:" not in diagnostics, diagnostics
            print("ok   c_editing_unicode_multicursor_comments_undo_redo", flush=True)
        except BaseException:
            print(log_path.read_text(), file=sys.stderr)
            raise
        finally:
            if editor.poll() is None:
                editor.terminate()
                editor.wait(timeout=8)
