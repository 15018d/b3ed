#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Встроенные языки: настоящая раскраска окна при отключённых Lua-плагинах."""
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
with tempfile.TemporaryDirectory(prefix="b3ed-syntax-languages-") as temporary:
    root = Path(temporary)
    binary = root / "b3ed"
    shutil.copy2(source_binary, binary)
    for name in ("Makefile", "GNUmakefile", "rules.mk", "README.md", "Main.java", "pom.xml", "schema.xsd", "icon.svg", "view.fxml"):
        work = root / ("case-" + name)
        cfg = work / "config/b3ed"
        (cfg / "themes").mkdir(parents=True)
        theme = {"base": "dark", "name": "Syntax probe", "syntax": {
            "comment": "#11EE22", "label": "#EE2211", "variable.builtin": "#1122EE",
            "keyword": "#11EE22", "constant": "#EE2211", "number": "#1122EE",
            "type": "#EE2211", "tag": "#EE2211", "property": "#1122EE"}}
        (cfg / "themes/probe.json").write_text(json.dumps(theme))
        (cfg / "settings.json").write_text(json.dumps({"plugins": False, "lsp": False, "git": False,
            "hot_exit": False, "caret_blink": False, "syntax_highlighting": True, "font_size": 22, "color_theme": "themes/probe.json"}))
        path = work / name
        source = "# Comment\nBUILD_TARGET: dependency\n\t$(CC) $< -o $@\n"
        if name.endswith(".md"):
            source = "# Heading\n\n**strong** and *emphasis*.\n\n```cpp\nint function() { return 4242; }\n```\n"
        elif name.endswith(".java"):
            source = "package demo;\npublic class Main { static final int LIMIT = 4242; }\n"
        elif name.endswith((".xml", ".xsd", ".svg", ".fxml")):
            source = '<?xml version="1.0"?>\n<!-- note -->\n<root attribute="value"><child/></root>\n'
        path.write_text(source)
        environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"), XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
        log_path = work / "editor.log"
        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(path)], env=environment, stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
                for color in ("11EE22", "EE2211", "1122EE"):
                    subprocess.run([sys.executable, str(here / "xpixels.py"), "count", "0", "65", "1200", "400", color, "10"], check=True)
                subprocess.run([sys.executable, str(here / "xkeys.py"), "ctrl+q"], check=True)
                assert editor.wait(timeout=10) == 0
                contents = log_path.read_text()
                assert "Sanitizer" not in contents and "runtime error:" not in contents, contents
                assert path.read_text() == source
                print("ok   syntax_" + name, flush=True)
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
