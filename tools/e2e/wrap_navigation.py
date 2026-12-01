#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Home/End и выделение на мягком переносе с настоящим шрифтом и вводом."""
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
    os.execvp("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1600x1000x24", sys.executable, __file__, *sys.argv[1:]])
os.environ.pop("WAYLAND_DISPLAY", None)
os.environ["SDL_VIDEO_DRIVER"] = "x11"
binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/debug/src/app/b3ed").resolve()


def keys(*steps):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)


with tempfile.TemporaryDirectory(prefix="b3ed-wrap-navigation-") as temporary:
    work = Path(temporary)
    config = work / "config/b3ed"
    config.mkdir(parents=True)
    (config / "settings.json").write_text(json.dumps({
        "hot_exit": False, "caret_blink": False, "font_face": "DejaVu Sans Mono", "font_size": 15,
        "word_wrap": True, "plugins": False, "git": False, "lsp": False, "auto_complete": False}))
    source = work / "source.txt"
    original = "a" * 1200 + "\nshort\n"
    source.write_text(original)
    environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
    log_path = work / "editor.log"
    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(source)], env=environment,
                                  stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))

            def saved():
                keys("ctrl+s")
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline:
                    value = source.read_text()
                    if value != original:
                        return value
                    time.sleep(.02)
                raise AssertionError("Edited document was not saved")

            # End не пропускает символ и повторно остаётся на той же границе.
            keys("ctrl+Home", "End", "End", "shift+Home", "text:X")
            value = saved()
            assert value.startswith("X") and value.endswith("\nshort\n"), value
            length = len(original) - len(value) + 1
            assert 20 < length < 400, length
            assert value == "X" + "a" * (1200 - length) + "\nshort\n", value
            print("ok   wrapped_end_repeat_and_select_home", flush=True)

            keys("ctrl+z", "ctrl+s", "sleep:0.3", "ctrl+Home", "Down", "Home", "shift+End", "text:Y")
            value = saved()
            assert value == "a" * length + "Y" + "a" * (1200 - 2 * length) + "\nshort\n", value
            print("ok   wrapped_home_and_select_end_on_continuation", flush=True)

            keys("ctrl+z", "ctrl+s", "sleep:0.3", "ctrl+Home", "End", "Down", "shift+Home", "text:Z")
            value = saved()
            assert value == "a" * length + "Z" + "a" * (1200 - 2 * length) + "\nshort\n", value
            print("ok   wrapped_end_vertical_goal", flush=True)

            keys("ctrl+q")
            assert editor.wait(timeout=10) == 0, log_path.read_text()
            output = log_path.read_text()
            assert "Sanitizer" not in output and "runtime error:" not in output, output
        except BaseException:
            print(log_path.read_text(), file=sys.stderr)
            raise
        finally:
            if editor.poll() is None:
                editor.kill()
                editor.wait()
