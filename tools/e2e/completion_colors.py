#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Цвета C после дополнения заголовка и атомарной вставки вызова вместе с #include."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

here = Path(__file__).resolve().parent
if not os.environ.get("B3ED_E2E_IN_XVFB"):
    os.environ["B3ED_E2E_IN_XVFB"] = "1"
    os.execvp("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1600x1000x24", sys.executable, __file__, *sys.argv[1:]])
os.environ.pop("WAYLAND_DISPLAY", None)
os.environ["SDL_VIDEO_DRIVER"] = "x11"
source_binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/debug/src/app/b3ed").resolve()


def keys(*steps):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)


with tempfile.TemporaryDirectory(prefix="b3ed-completion-colors-") as temporary:
    root = Path(temporary)
    binary = root / "b3ed"
    shutil.copy2(source_binary, binary)
    for mode in ("include_header", "include_symbol"):
        work = root / mode
        cfg = work / "config/b3ed"
        (cfg / "themes").mkdir(parents=True)
        (cfg / "themes/probe.json").write_text(json.dumps({"base": "dark", "name": "Include colors", "syntax": {
            "string": "#11EE22", "keyword": "#EE2211", "number": "#1122EE", "comment": "#EEDD11"}}))
        (cfg / "settings.json").write_text(json.dumps({"hot_exit": False, "git": False, "plugins": False,
            "auto_complete": True, "syntax_highlighting": True, "caret_blink": False, "font_size": 15, "color_theme": "themes/probe.json",
            "lsp": True, "lsp_servers": {"clangd": {"command": [sys.executable, str(here / "completion_server.py"), mode]}}}))
        path = work / "main.c"
        source = "int main(void) {\n    pri;\n    return 4242;\n}\n"
        if mode == "include_header":
            source = "#include <st>\n\nint main(void) { return 4242; }\n"
        path.write_text(source)
        environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"), XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
        log_path = work / "editor.log"
        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(path)], env=environment, stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
                if mode == "include_header":
                    keys("ctrl+Home", "End", "Left", "ctrl+space", "sleep:0.8", "Tab")
                    expected = source.replace("<st>", "<stdio.h>")
                else:
                    keys("ctrl+Home", "Down", "End", "Left", "ctrl+space", "sleep:0.8", "Tab")
                    expected = "#include <stdio.h>\n" + source.replace("pri;", 'printf("value");')
                keys("ctrl+s", "sleep:0.4")
                assert path.read_text() == expected, (path.read_text(), expected)
                # В верхней части файла зелёным может быть только литерал <stdio.h>,
                # а не строка аргумента printf ниже. Ошибка дерева превращала его в комментарий.
                subprocess.run([sys.executable, str(here / "xpixels.py"), "count", "45", "65", "600", "50", "11EE22", "5"], check=True)
                keys("ctrl+z", "ctrl+s", "sleep:0.3")
                assert path.read_text() == source
                keys("ctrl+shift+z", "ctrl+s", "sleep:0.4")
                assert path.read_text() == expected
                subprocess.run([sys.executable, str(here / "xpixels.py"), "count", "45", "65", "600", "50", "11EE22", "5"], check=True)
                keys("ctrl+q")
                assert editor.wait(timeout=10) == 0
                contents = log_path.read_text()
                assert "Sanitizer" not in contents and "runtime error:" not in contents, contents
                print("ok   completion_colors_" + mode, flush=True)
            except BaseException:
                print(log_path.read_text(), flush=True)
                raise
            finally:
                if editor.poll() is None:
                    editor.terminate()
                    try:
                        editor.wait(timeout=8)
                    except subprocess.TimeoutExpired:
                        editor.kill()
                        editor.wait(timeout=8)
