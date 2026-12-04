#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Базовое меню, явное включение Project/Code и пользовательские дополнения."""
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
        assert time.monotonic() < deadline, "Menu did not reach the expected state"
        time.sleep(.02)


def bar():
    return subprocess.check_output([sys.executable, str(here / "xpixels.py"),
                                    "hash", "0", "0", "1000", "30"])


with tempfile.TemporaryDirectory(prefix="b3ed-base-menus-") as temporary:
    work = Path(temporary)
    config = work / "config/b3ed"
    config.mkdir(parents=True)
    settings = {"hot_exit": False, "caret_blink": False, "file_dialogs": "builtin"}
    settings_file = config / "settings.json"
    settings_file.write_text(json.dumps(settings))
    (config / "keybindings.json").write_text(json.dumps([
        {"keys": ["f5"], "command": "app.reload_config"},
        {"keys": ["f6"], "command": "app.open_menu", "args": {"id": "project"}},
        {"keys": ["f7"], "command": "app.open_menu", "args": {"id": "code"}}]))
    source = work / "source.txt"
    source.write_text("")
    project = work / "project"
    project.mkdir()
    inside = project / "inside.txt"
    inside.write_text("inside")
    environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"),
                       B3ED_LOG="debug")
    log_path = work / "editor.log"
    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(source)],
                                  env=environment, stdout=log, stderr=subprocess.STDOUT)
        try:
            until(lambda: "startup: first frame" in log_path.read_text() or editor.poll() is not None)
            assert editor.poll() is None, log_path.read_text()
            keys("text:SAVED", "alt+f", "text:ignored", *(["Down"] * 4), "Return")
            until(lambda: source.read_text() == "SAVED")
            print("ok   base_menu_saves_text_and_blocks_input_behind_popup", flush=True)
            keys("move:800,400", "sleep:0.2")
            original = bar()
            for key in ("menu_project", "menu_code"):
                settings[key] = True
                settings_file.write_text(json.dumps(settings))
                keys("F5")
                until(lambda: bar() != original)
                settings[key] = False
                settings_file.write_text(json.dumps(settings))
                keys("F5")
                until(lambda: bar() == original)
            print("ok   optional_Project_and_Code_menus_reload_independently", flush=True)
            keys("F6", "Return", "ctrl+a", "text:" + str(project) + "/", "Return",
                 "sleep:0.3", "ctrl+p", "text:inside.txt", "sleep:0.4", "Return",
                 "ctrl+End", "text:OPENED", "ctrl+s")
            until(lambda: inside.read_text() == "insideOPENED")
            print("ok   hidden_Project_menu_keeps_explicit_folder_and_search_commands", flush=True)
            keys("F7", "Return", "text:Python", "Return", "sleep:0.3")
            until(lambda: "syntax: parser worker started" in log_path.read_text())
            print("ok   hidden_Code_menu_keeps_explicit_syntax_selection", flush=True)
            (config / "menu.json").write_text(json.dumps([
                {"id": "file", "children": [{"caption": "Insert custom text",
                 "command": "editor.insert", "args": {"text": "USER"}}]}]))
            keys("F5", "alt+f", "Up", "Return", "ctrl+s")
            until(lambda: inside.read_text() == "insideOPENEDUSER")
            print("ok   user_menu_extends_base_menu_after_reload", flush=True)
            keys("ctrl+q")
            assert editor.wait(timeout=10) == 0, log_path.read_text()
            output = log_path.read_text()
            assert "Sanitizer" not in output and "runtime error:" not in output, output
        except BaseException:
            print(log_path.read_text(), file=sys.stderr)
            raise
        finally:
            if editor.poll() is None:
                editor.terminate()
                editor.wait(timeout=10)
