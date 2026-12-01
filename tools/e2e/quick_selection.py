#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Выбор Ctrl+P переживает фоновое обновление, новый запрос и исчезновение пункта."""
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
    print("skip quick_selection: the controlled read shim requires Linux")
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
        assert time.monotonic() < deadline, "Quick selection did not reach the expected state"
        time.sleep(.02)


with tempfile.TemporaryDirectory(prefix="b3ed-quick-selection-") as temporary:
    root = Path(temporary)
    shim = root / "read_gate.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-pthread", str(here / "read_gate.c"),
                    "-ldl", "-o", str(shim)], check=True)
    linked = subprocess.check_output(["ldd", str(binary)], text=True)
    asan = re.search(r"libasan\S* => (\S+)", linked)
    preload = [asan.group(1)] if asan else []
    preload.append(str(shim))
    for count in (2, 20):
        work = root / str(count)
        project, config = work / "project", work / "config/b3ed"
        config.mkdir(parents=True)
        paths = []
        # Равные имена и разные длины путей дают однозначный порядок результатов.
        for index in range(count + 1):
            path = project / ("x" * (index + 1)) / "choice.txt"
            path.parent.mkdir(parents=True)
            path.write_text(str(index))
            paths.append(path)
        ignore = project / ".gitignore"
        ignore.write_text("# initial\n")
        (config / "settings.json").write_text(json.dumps({"hot_exit": False, "plugins": False,
            "git": False, "lsp": False, "auto_complete": False, "caret_blink": False}))
        control = work / "read"
        held, entered = [Path(str(control) + suffix) for suffix in (".hold", ".entered")]
        environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
            XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"),
            LD_PRELOAD=":".join(preload), B3ED_E2E_READ_TARGET=str(ignore),
            B3ED_E2E_READ_CONTROL=str(control))
        log_path = work / "editor.log"
        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(project), *map(str, paths[:count])],
                                      env=environment, stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
                chosen = 1 if count == 2 else 17
                keys("ctrl+p", "text:choice", *(["Down"] * chosen))
                held.touch()
                ignore.write_text("# updated\n")
                until(entered.exists)
                held.unlink()
                keys("sleep:0.5", "Return", "sleep:0.3", "ctrl+End", "text:S", "ctrl+s")
                until(lambda: paths[chosen].read_text() == str(chosen) + "S")
                assert paths[0].read_text() == "0", paths[0].read_text()
                print("ok   quick_selection_refresh_keeps_" + ("chosen_file" if count == 2 else "scrolled_choice"), flush=True)
                if count == 2:
                    # Тот же запрос, введённый заново, начинает новый выбор с первого пункта.
                    keys("ctrl+p", "text:choice", "Down", "ctrl+a", "text:choice", "Return",
                         "sleep:0.3", "ctrl+End", "text:R", "ctrl+s")
                    until(lambda: paths[0].read_text() == "0R")
                    print("ok   quick_selection_new_query_resets_choice", flush=True)
                    # Закрытый файл исчезает: старый выбор не должен создавать его заново.
                    keys("ctrl+p", "text:choice", "Down", "Down")
                    entered.unlink(missing_ok=True)
                    held.touch()
                    renamed = project / "renamed.txt"
                    paths[2].rename(renamed)
                    until(entered.exists)
                    held.unlink()
                    keys("sleep:0.5", "Return", "sleep:0.3", "ctrl+End", "text:D", "ctrl+s")
                    until(lambda: paths[0].read_text() == "0RD")
                    assert not paths[2].exists(), "Picker recreated a removed choice"
                    assert renamed.read_text() == "2", renamed.read_text()
                    print("ok   quick_selection_removed_item_falls_back_to_first_result", flush=True)
                keys("ctrl+q")
                assert editor.wait(timeout=10) == 0, log_path.read_text()
                output = log_path.read_text()
                assert "Sanitizer" not in output and "runtime error:" not in output, output
            except BaseException:
                print(log_path.read_text(), file=sys.stderr)
                print({str(path): path.read_text() if path.exists() else None for path in paths}, file=sys.stderr)
                raise
            finally:
                held.unlink(missing_ok=True)
                if editor.poll() is None:
                    editor.kill()
                    editor.wait()
