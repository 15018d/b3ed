#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Предпросмотр, выбор строк/файлов, защита от устаревших правок и Undo."""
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


def until(test):
    deadline = time.monotonic() + 10
    while not test():
        assert time.monotonic() < deadline, "Expected editor output did not arrive"
        time.sleep(.04)


with tempfile.TemporaryDirectory(prefix="b3ed-project-replace-") as temp:
    root = Path(temp)
    project = root / "project"
    project.mkdir()
    cfg = root / "config/b3ed"
    cfg.mkdir(parents=True)
    (cfg / "settings.json").write_text(json.dumps({"hot_exit": False, "file_dialogs": "builtin",
        "auto_save": "off", "plugins": False, "git": False, "lsp": False, "auto_complete": False}))
    a, b, c, d = (project / (letter + ".txt") for letter in "abcd")
    a.write_bytes(b"old old\r\n")
    b.write_text("old\n")
    c.write_text("old\n")
    d.write_text("open ")
    env = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"), XDG_STATE_HOME=str(root / "state"),
               XDG_DATA_HOME=str(root / "data"))
    log_path = root / "editor.log"
    with log_path.open("w") as log:
        proc = subprocess.Popen([str(binary), "--no-session", str(project), str(d)],
                                env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            keys("ctrl+End", "text:old", "ctrl+shift+h", "text:old", "Tab", "text:NEW",
                 "Tab", "ctrl+a", "text:" + str(project), "Return", "sleep:0.6")
            # Строка 4 — первое совпадение a, строка 9 — заголовок b.
            keys("ctrl+Home", *["Down"] * 4, "space", *["Down"] * 5, "space")
            c.write_text("old changed since preview\n")
            keys("ctrl+Return")
            until(lambda: a.read_bytes() == b"old NEW\r\n")
            report = root / "report.txt"
            keys("sleep:0.5", "ctrl+shift+s", "ctrl+a", "text:" + str(report), "Return")
            until(report.exists)
            result = report.read_text()
            assert "Changed 2 files; skipped 1" in result and "Skipped c.txt" in result, result
            assert "->  NEW old" in result and "->  old NEW" in result, result
            assert b.read_text() == "old\n" and c.read_text() == "old changed since preview\n"
            assert d.read_text() == "open "
            keys("ctrl+o", "ctrl+a", "text:" + str(d), "Return", "sleep:0.4", "ctrl+s")
            until(lambda: d.read_text() == "open NEW")
            keys("ctrl+z", "ctrl+s")
            until(lambda: d.read_text() == "open old")
            keys("ctrl+q")
            assert proc.wait(timeout=10) == 0
            assert "Sanitizer" not in log_path.read_text()
            print("ok   project_replace_preview_selection_conflict_crlf_dirty_buffer_undo")
        except BaseException:
            print(log_path.read_text(), file=sys.stderr)
            raise
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
