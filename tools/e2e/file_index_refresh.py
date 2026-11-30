#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Ctrl+P: очистка старого списка при медленном обходе и обновление открытой панели."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

here = Path(__file__).resolve().parent
if not sys.platform.startswith("linux"):
    print("skip file_index_refresh: the controlled read shim requires Linux")
    raise SystemExit(0)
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
        assert time.monotonic() < deadline, "File index did not reach the expected state"
        time.sleep(.02)


with tempfile.TemporaryDirectory(prefix="b3ed-index-refresh-") as temporary:
    work = Path(temporary)
    project, config = work / "project", work / "config/b3ed"
    project.mkdir()
    config.mkdir(parents=True)
    probe, discarded = work / "probe.txt", project / "discarded.txt"
    probe.write_text("")
    discarded.write_text("old")
    ignore = project / ".gitignore"
    ignore.write_text("# initial\n")
    settings = {"hot_exit": False, "plugins": False, "lsp": False, "git": False,
                "auto_complete": False, "caret_blink": False, "file_dialogs": "builtin"}
    (config / "settings.json").write_text(json.dumps(settings))
    (config / "keybindings.json").write_text(json.dumps([
        {"keys": ["f5"], "command": "app.reload_config"}]))
    shim = work / "read_gate.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-pthread", str(here / "read_gate.c"),
                    "-ldl", "-o", str(shim)], check=True)
    linked = subprocess.check_output(["ldd", str(binary)], text=True)
    asan = re.search(r"libasan\S* => (\S+)", linked)
    preload = [asan.group(1)] if asan else []
    preload.append(str(shim))
    control = work / "read"
    held, entered = [Path(str(control) + suffix) for suffix in (".hold", ".entered")]
    environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"),
                       LD_PRELOAD=":".join(preload), B3ED_E2E_READ_TARGET=str(ignore),
                       B3ED_E2E_READ_CONTROL=str(control))
    log_path = work / "editor.log"
    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(project), str(probe)],
                                  env=environment, stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            keys("ctrl+p", "text:discarded", "sleep:0.4")
            held.touch()
            ignore.write_text("discarded.txt\n")
            until(entered.exists)
            keys("Return", "Escape", "text:S", "ctrl+s")
            until(lambda: probe.read_text() == "S")
            assert discarded.read_text() == "old", discarded.read_text()
            print("ok   index_refresh_drops_stale_choices_during_blocked_scan", flush=True)

            arrived = project / "arrived.txt"
            arrived.write_text("")
            keys("ctrl+p", "text:arrived")
            held.unlink()
            # Запрос не меняем: готовый результат должен появиться в уже открытой панели.
            keys("sleep:0.5", "Return", "sleep:0.3", "text:R", "ctrl+s")
            until(lambda: arrived.read_text() == "R")
            keys("ctrl+w")
            print("ok   index_refresh_publishes_latest_results_without_retyping", flush=True)

            keys("ctrl+p", "text:arrived", "sleep:0.3")
            renamed = project / "renamed.txt"
            arrived.rename(renamed)
            keys("sleep:0.5", "Return", "Escape", "text:D", "ctrl+s")
            until(lambda: probe.read_text() == "SD")
            assert not arrived.exists(), "Picker recreated a renamed file"
            keys("ctrl+p", "text:renamed", "sleep:0.3", "Return", "sleep:0.3", "ctrl+End", "text:N", "ctrl+s")
            until(lambda: renamed.read_text() == "RN")
            keys("ctrl+w")
            print("ok   index_refresh_tracks_renames_while_picker_is_open", flush=True)

            keys("ctrl+p", "text:renamed", "sleep:0.3")
            settings["file_exclude_patterns"] = ["renamed.txt"]
            (config / "settings.json").write_text(json.dumps(settings))
            keys("F5", "sleep:0.5", "Return", "Escape", "text:F", "ctrl+s")
            until(lambda: probe.read_text() == "SDF")
            assert renamed.read_text() == "RN", renamed.read_text()
            print("ok   index_refresh_applies_settings_to_open_picker", flush=True)
            keys("ctrl+q")
            assert editor.wait(timeout=10) == 0, log_path.read_text()
            output = log_path.read_text()
            assert "Sanitizer" not in output and "runtime error:" not in output, output
        except BaseException:
            print(log_path.read_text(), file=sys.stderr)
            raise
        finally:
            held.unlink(missing_ok=True)
            if editor.poll() is None:
                editor.kill()
                editor.wait()
