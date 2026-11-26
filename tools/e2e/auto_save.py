#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Автосохранение без новых событий: палитра, накопленный ввод, включение на грязном файле.

B3ED_E2E_AUTOSAVE_LOAD=1: редактор и два конкурирующих процесса на одном CPU.
"""
import json
import os
import re
from pathlib import Path
import signal
import statistics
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


def wait_for(predicate):
    deadline = time.monotonic() + 4
    while not predicate():
        assert time.monotonic() < deadline, "Auto save did not reach the expected state"
        time.sleep(.01)


load = []
try:
    if os.environ.get("B3ED_E2E_AUTOSAVE_LOAD") == "1":
        if sys.platform.startswith("freebsd"):
            # cpuset базовой системы меняет affinity процесса; потомки наследуют её.
            mask = subprocess.check_output(["cpuset", "-g", "-p", str(os.getpid())], text=True)
            first = re.search(r"mask:\s*(\d+)", mask)
            if not first:
                raise RuntimeError("Cannot read the current CPU affinity: " + mask)
            subprocess.run(["cpuset", "-l", first[1], "-p", str(os.getpid())], check=True)
        else:
            os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})
        load = [subprocess.Popen([sys.executable, "-c", "while True: pass"]) for _ in range(2)]
    with tempfile.TemporaryDirectory(prefix="b3ed-auto-save-") as temporary:
        root = Path(temporary)
        config = root / "config/b3ed"
        config.mkdir(parents=True)
        settings = {"hot_exit": False, "lsp": False, "git": False, "plugins": False,
                    "caret_blink": False, "auto_complete": False, "auto_save": "off", "auto_save_delay": 100}
        (config / "settings.json").write_text(json.dumps(settings))
        (config / "keybindings.json").write_text('[{"keys":["f6"],"command":"app.toggle_auto_save"}]')
        source = root / "source.txt"
        source.write_text("")
        environment = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"),
                           XDG_STATE_HOME=str(root / "state"), XDG_DATA_HOME=str(root / "data"))
        with (root / "editor.log").open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(source)], env=environment,
                                      stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
                latencies = []
                for iteration in range(int(os.environ.get("B3ED_E2E_AUTOSAVE_ROUNDS", "8"))):
                    keys("ctrl+a", "BackSpace")
                    # Останавливаем UI: вся последовательность попадёт в одну пачку.
                    editor.send_signal(signal.SIGSTOP)
                    expected = f"queued-{iteration}"
                    keys("ctrl+shift+p", "text:Toggle Auto Save", "Return", "text:" + expected)
                    started = time.monotonic()
                    editor.send_signal(signal.SIGCONT)
                    # Больше ничего не посылаем: пробуждение по таймеру обязано сработать само.
                    wait_for(lambda: source.read_text() == expected)
                    latencies.append((time.monotonic() - started) * 1000)
                    keys("F6")
                    wait_for(lambda: json.loads((config / "settings.json").read_text()).get("auto_save") == "off")
                print("ok   autosave_palette_queued_input_and_idle_timer", flush=True)
                print(f"queued input to saved file: median={statistics.median(latencies):.1f} ms, "
                      f"max={max(latencies):.1f} ms, rounds={len(latencies)}", flush=True)

                keys("ctrl+a", "text:dirty while disabled")
                time.sleep(.3)
                assert source.read_text() == expected
                print("ok   autosave_off_keeps_changes_unsaved", flush=True)
                keys("F6")
                wait_for(lambda: source.read_text() == "dirty while disabled")
                print("ok   autosave_enabling_schedules_existing_changes", flush=True)
                keys("ctrl+q")
                editor.wait(timeout=8)
                assert editor.returncode == 0
            except BaseException:
                log.flush()
                print((root / "editor.log").read_text(), file=sys.stderr)
                print("Settings:", (config / "settings.json").read_text(), file=sys.stderr)
                print("Saved file:", source.read_text(), file=sys.stderr)
                raise
            finally:
                if editor.poll() is None:
                    editor.send_signal(signal.SIGCONT)
                    editor.terminate()
                    editor.wait(timeout=8)
        diagnostics = (root / "editor.log").read_text()
        assert "Sanitizer" not in diagnostics and "runtime error:" not in diagnostics, diagnostics
finally:
    for process in load:
        process.terminate()
    for process in load:
        process.wait(timeout=3)
