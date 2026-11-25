#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Отмена фонового плана замен настоящим вводом до его применения."""
import importlib.util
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
# Пакет событий идёт без межклавишных пауз: правка/отмена обгоняет проход по 12 МиБ.
# Обычный ввод подготовки сохраняет штатные задержки xkeys.
sys.dont_write_bytecode = True
saved_args = sys.argv
sys.argv = [str(here / "xkeys.py")]
spec = importlib.util.spec_from_file_location("keys", here / "xkeys.py")
keys = importlib.util.module_from_spec(spec)
spec.loader.exec_module(keys)
sys.argv = saved_args


def steps(*items):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *items], check=True)


scenarios = ["replace_async_version", "replace_async_selection", "replace_async_replacement",
             "replace_async_query", "replace_async_cancel", "replace_async_close", "replace_async_switch", "replace_async_retry", "replace_async_scope", "replace_async_unscope"]
original = "padding padding padding\n" * 524288 + "needle\n"
with tempfile.TemporaryDirectory(prefix="b3ed-replace-") as temporary:
    root = Path(temporary)
    for name in scenarios:
        if os.environ.get("B3ED_E2E_FILTER", "") not in name:
            continue
        work = root / name
        cfg = work / "config/b3ed"
        cfg.mkdir(parents=True)
        (cfg / "settings.json").write_text(json.dumps({"hot_exit": False, "caret_blink": False, "git": False,
            "lsp": False, "auto_complete": False, "auto_save": "off", "word_wrap": False}))
        (cfg / "keybindings.json").write_text(json.dumps([
            {"keys": ["f7"], "command": "app.focus_group", "args": {"index": 0}},
            {"keys": ["f8"], "command": "app.save_all"}]))
        a, b = work / "a.txt", work / "b.txt"
        source = "needle\n" + original[:-7] if name == "replace_async_retry" else original
        a.write_text(source)
        b.write_text("other\n")
        environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"), XDG_STATE_HOME=str(work / "state"),
                           XDG_DATA_HOME=str(work / "data"))
        log_path = work / "editor.log"
        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(b), str(a)], env=environment,
                                      stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
                if name == "replace_async_scope":
                    steps("ctrl+Home", "shift+End", "ctrl+h", "text:needle", "sleep:1", "Tab", "text:X")
                elif name == "replace_async_unscope":
                    steps("ctrl+a", "ctrl+h", "text:needle", "alt+s", "sleep:1", "Tab", "text:X")
                elif name == "replace_async_retry":
                    steps("ctrl+h", "alt+r", r"text:needle(?=[\s\S]*\z)", "sleep:1", "Tab", "text:X")
                else:
                    steps("ctrl+h", "text:needle", "sleep:1", "Tab", "text:X")
                keys.STEP_DELAY = 0
                if name == "replace_async_retry":
                    keys.tap("Return")
                    keys.tap("ctrl+a")
                    keys.type_char("Y")
                    keys.tap("Return")
                else:
                    keys.tap("ctrl+alt+Return")
                if name in {"replace_async_version", "replace_async_selection"}:
                    keys.tap("F7")
                    keys.tap("ctrl+Home")
                    if name == "replace_async_version":
                        keys.type_char("Z")
                elif name == "replace_async_replacement":
                    keys.tap("ctrl+a")
                    keys.type_char("Y")
                elif name == "replace_async_query":
                    keys.tap("shift+Tab")
                    keys.tap("ctrl+a")
                    keys.type_char("p")
                elif name in {"replace_async_scope", "replace_async_unscope"}:
                    keys.tap("alt+s")
                elif name == "replace_async_cancel":
                    keys.tap("Escape")
                elif name == "replace_async_close":
                    keys.tap("ctrl+w")
                elif name == "replace_async_switch":
                    keys.tap("ctrl+Tab")
                time.sleep(1)
                if name == "replace_async_selection":
                    steps("text:Z")
                expected = "Z" + original if name in {"replace_async_version", "replace_async_selection"} else original
                if name == "replace_async_retry":
                    expected = "Y" + source[6:]
                    deadline = time.monotonic() + 8
                    while a.read_text() != expected and time.monotonic() < deadline:
                        steps("F8", "sleep:0.2")
                    steps("ctrl+q")
                else:
                    steps("F8", "sleep:0.4", "ctrl+q")
                assert editor.wait(timeout=10) == 0, log_path.read_text()
                assert a.read_text() == expected, f"{name}: stale replacement modified the source"
                assert b.read_text() == "other\n", f"{name}: replacement modified another buffer"
                output = log_path.read_text()
                assert "Sanitizer" not in output and "runtime error:" not in output, output
                print("ok  ", name, flush=True)
            except BaseException:
                print(log_path.read_text(), file=sys.stderr)
                raise
            finally:
                if editor.poll() is None:
                    editor.kill()
                    editor.wait()
