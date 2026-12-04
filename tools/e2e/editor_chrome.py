#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Дерево при смене вкладки, путь при наведении и кнопки строки состояния."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

here = Path(__file__).resolve().parent
if not os.environ.get("B3ED_E2E_IN_XVFB"):
    os.environ["B3ED_E2E_IN_XVFB"] = "1"
    os.execvp("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1600x1000x24",
                          sys.executable, __file__, *sys.argv[1:]])
os.environ.pop("WAYLAND_DISPLAY", None)
os.environ["SDL_VIDEO_DRIVER"] = "x11"
binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/debug/src/app/b3ed").resolve()


def keys(*steps):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)


def crop(x, y, width, height):
    return subprocess.check_output([sys.executable, str(here / "xpixels.py"), "hash",
                                    *map(str, (x, y, width, height))], text=True)


def until(predicate, message):
    deadline = time.monotonic() + 5
    while not predicate():
        assert time.monotonic() < deadline, message
        time.sleep(.025)


with tempfile.TemporaryDirectory(prefix="b3ed-chrome-") as directory:
    work = Path(directory)
    project = work / "project"
    one = project / "a" / "one.cpp"
    two = project / "b" / "two.cpp"
    for path in (one, two):
        path.parent.mkdir(parents=True)
        path.write_text("int value;\n")
    for index in range(60):
        (project / f"file{index}.txt").touch()
    config = work / "config/b3ed"
    config.mkdir(parents=True)
    (config / "settings.json").write_text(json.dumps({
        "hot_exit": False, "plugins": False, "caret_blink": False, "git": False, "lsp": False,
        "auto_complete": False, "syntax_highlighting": True, "color_theme": "dark",
    }))
    environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
    log_path = work / "editor.log"
    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(project), str(one), str(two)],
                                  env=environment, stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            initial = crop(0, 40, 254, 160)
            keys("ctrl+Tab")
            until(lambda: crop(0, 40, 254, 160) != initial, "Active folder marker did not change")
            keys("ctrl+shift+e", "End", "Escape")
            bottom = crop(0, 40, 255, 710)
            keys("ctrl+Tab")
            time.sleep(.2)
            assert crop(0, 40, 255, 710) == bottom, "Changing tabs moved the scrolled side bar"
            print("ok   editor_chrome_tree_marks_active_tab_without_scroll", flush=True)

            keys("move:800,330")
            under_tab = crop(288, 70, 650, 32)
            keys("move:290,48")
            until(lambda: crop(288, 70, 650, 32) != under_tab, "Tab tooltip did not appear")
            keys("move:800,330")
            until(lambda: crop(288, 70, 650, 32) == under_tab, "Tab tooltip did not close")
            print("ok   editor_chrome_tab_tooltip", flush=True)

            keys("drag:1114,788,1114,788", "text:CRLF", "Return", "ctrl+s")
            until(lambda: two.read_bytes() == b"int value;\r\n", "Status bar did not change line endings")
            keys("move:800,330")
            before_syntax = crop(1140, 778, 56, 20)
            keys("drag:1170,788,1170,788", "text:Plain Text", "Return", "move:800,330")
            until(lambda: crop(1140, 778, 56, 20) != before_syntax, "Status bar did not change syntax")
            print("ok   editor_chrome_status_actions", flush=True)
            keys("ctrl+q")
            assert editor.wait(timeout=10) == 0
        except BaseException:
            print(log_path.read_text(), flush=True)
            raise
        finally:
            if editor.poll() is None:
                editor.terminate()
                editor.wait(timeout=8)
