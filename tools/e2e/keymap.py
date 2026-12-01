#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Контекстные последовательности, перезагрузка и отключение уже использованных клавиш."""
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


def until(predicate):
    deadline = time.monotonic() + 5
    while not predicate():
        assert time.monotonic() < deadline, "Keymap did not reach the expected state"
        time.sleep(.02)


with tempfile.TemporaryDirectory(prefix="b3ed-keymap-") as temporary:
    work = Path(temporary)
    config = work / "config/b3ed"
    config.mkdir(parents=True)
    (config / "settings.json").write_text(json.dumps({"hot_exit": False, "caret_blink": False,
        "plugins": False, "git": False, "lsp": False, "auto_complete": False}))
    bindings = [
        {"keys": ["f5"], "command": "app.reload_config"},
        {"keys": ["ctrl+j"], "command": "editor.insert", "args": {"text": "short"}},
        {"keys": ["ctrl+j", "ctrl+u"], "command": "editor.insert", "args": {"text": "long"},
         "context": [{"key": "selection_empty"}]},
        {"keys": ["ctrl+l"], "command": "editor.insert", "args": {"text": "old"}}]
    keybindings = config / "keybindings.json"
    keybindings.write_text(json.dumps(bindings))
    source = work / "source.txt"
    source.write_text("")
    environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
    log_path = work / "editor.log"
    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(source)], env=environment,
                                  stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            keys("ctrl+j", "ctrl+u", "ctrl+s")
            until(lambda: source.read_text() == "long")
            keys("ctrl+a", "ctrl+j", "ctrl+s")
            until(lambda: source.read_text() == "short")
            print("ok   keymap_context_changes_prefix_priority", flush=True)
            keys("ctrl+End", "ctrl+l", "ctrl+s")
            until(lambda: source.read_text() == "shortold")
            bindings[-1]["args"]["text"] = "new"
            keybindings.write_text(json.dumps(bindings))
            keys("F5", "ctrl+l", "ctrl+s")
            until(lambda: source.read_text() == "shortoldnew")
            print("ok   keymap_reload_replaces_cached_binding", flush=True)
            bindings[-1] = {"keys": ["ctrl+l"], "command": ""}
            keybindings.write_text(json.dumps(bindings))
            keys("F5", "ctrl+l", "ctrl+s", "sleep:0.2")
            assert source.read_text() == "shortoldnew", source.read_text()
            print("ok   keymap_disable_removes_cached_binding", flush=True)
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
