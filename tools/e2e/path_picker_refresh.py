#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Встроенный файловый диалог обновляется после создания и переименования без ввода."""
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


def until(predicate):
    deadline = time.monotonic() + 5
    while not predicate():
        assert time.monotonic() < deadline, "File dialog did not apply the refreshed selection"
        time.sleep(.02)


with tempfile.TemporaryDirectory(prefix="b3ed-path-picker-") as temporary:
    work = Path(temporary)
    project, config = work / "project", work / "config/b3ed"
    project.mkdir()
    config.mkdir(parents=True)
    probe = project / "probe.txt"
    probe.write_text("")
    (config / "settings.json").write_text(json.dumps({
        "hot_exit": False, "auto_save": "off", "plugins": False, "lsp": False, "git": False,
        "auto_complete": False, "caret_blink": False, "file_dialogs": "builtin",
    }))
    environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
    log_path = work / "editor.log"
    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(probe)], env=environment,
                                  stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            keys("ctrl+o", "text:arr", "sleep:0.3")
            arrived = project / "arrived.txt"
            arrived.write_text("")
            # Запрос не меняем: старый список предлагал создать файл «arr».
            keys("sleep:0.7", "Return", "sleep:0.3", "text:R", "ctrl+s")
            until(lambda: arrived.read_text() == "R")
            assert not (project / "arr").exists(), "Dialog kept the stale new-file choice"
            print("ok   path_picker_refreshes_after_creation_without_retyping", flush=True)
            keys("sleep:0.2", "ctrl+w", "sleep:0.2")  # файл переименуем уже после закрытия буфера

            keys("ctrl+o", "text:arriv", "sleep:0.3")
            renamed = project / "arriving.txt"
            arrived.rename(renamed)
            keys("sleep:0.7", "Return", "sleep:0.3", "ctrl+End", "text:N", "ctrl+s")
            until(lambda: renamed.read_text() == "RN")
            assert not arrived.exists(), "Dialog recreated the renamed path"
            print("ok   path_picker_refreshes_after_rename_without_retyping", flush=True)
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
