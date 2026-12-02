#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""LSP commands distinguish disabled, missing, unconfigured and stopped servers."""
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


def status_hash():
    return subprocess.check_output([sys.executable, str(here / "xpixels.py"), "hash",
                                    "95", "778", "695", "20"], text=True)


def until(predicate, description):
    deadline = time.monotonic() + 5
    while not predicate():
        assert time.monotonic() < deadline, description
        time.sleep(.025)


with tempfile.TemporaryDirectory(prefix="b3ed-lsp-feedback-") as temporary:
    root = Path(temporary)
    config = root / "config/b3ed"
    config.mkdir(parents=True)
    settings_path = config / "settings.json"
    settings = {"lsp": False, "hot_exit": False, "plugins": False, "git": False,
                "caret_blink": False, "lsp_servers": {"clangd": {"command": ["b3ed-test-missing-lsp"]}}}
    settings_path.write_text(json.dumps(settings))
    (config / "keybindings.json").write_text(json.dumps([
        {"keys": ["f5"], "command": "app.reload_config"},
        {"keys": ["f6"], "command": "lsp.show_log"}]))
    document = root / "main.c"
    original = "int answer = 42;\n"
    document.write_text(original)
    env = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"),
               XDG_STATE_HOME=str(root / "state"), XDG_DATA_HOME=str(root / "data"))
    log_path = root / "editor.log"
    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(document)],
                                  env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            keys("F12")
            disabled = status_hash()
            settings["lsp"] = True
            settings_path.write_text(json.dumps(settings))
            keys("F5", "F12")
            until(lambda: status_hash() != disabled,
                  "Disabled LSP and a missing executable have the same explanation")
            missing = status_hash()
            print("ok   lsp_feedback_disabled_and_missing_are_distinct", flush=True)

            settings["lsp_servers"]["clangd"] = False
            settings_path.write_text(json.dumps(settings))
            keys("F5", "F12")
            until(lambda: status_hash() not in (disabled, missing),
                  "An unconfigured server has no distinct explanation")
            unconfigured = status_hash()
            print("ok   lsp_feedback_unconfigured_server", flush=True)

            settings["lsp_servers"]["clangd"] = {"command": [sys.executable, "-c", "raise SystemExit(2)"]}
            settings_path.write_text(json.dumps(settings))
            keys("F5", "sleep:0.5", "F12")
            until(lambda: status_hash() not in (disabled, missing, unconfigured),
                  "A stopped server has no distinct explanation")
            stopped = status_hash()
            keys("F6", "F12")
            until(lambda: status_hash() != stopped, "The log view suggests starting a language server")
            keys("ctrl+n", "F12")
            until(lambda: status_hash() not in (disabled, missing, unconfigured, stopped),
                  "An unsaved file has no distinct explanation")
            keys("ctrl+q")
            assert editor.wait(timeout=8) == 0
            assert document.read_text() == original
            diagnostics = log_path.read_text()
            assert "Sanitizer" not in diagnostics and "runtime error:" not in diagnostics, diagnostics
            print("ok   lsp_feedback_stopped_log_and_unsaved_file", flush=True)
        except BaseException:
            print(log_path.read_text(), file=sys.stderr)
            raise
        finally:
            if editor.poll() is None:
                editor.terminate()
                editor.wait(timeout=8)
