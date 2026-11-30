#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Общие правила .gitignore для Ctrl+P и Find in Files, обновление и отключение."""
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


def until(predicate, message):
    deadline = time.monotonic() + 8
    while not predicate():
        assert time.monotonic() < deadline, message
        time.sleep(.03)


with tempfile.TemporaryDirectory(prefix="b3ed-gitignore-") as temporary:
    work = Path(temporary)
    project, config = work / "project", work / "config/b3ed"
    config.mkdir(parents=True)
    for folder in ("src", "ignored", "visible"):
        (project / folder).mkdir(parents=True)
    rules = "ignored/\n*.log\n"
    ignore = project / ".gitignore"
    ignore.write_text(rules)
    (project / "src/.gitignore").write_text("!keep.log\n")
    visible, hidden = project / "visible/pick.txt", project / "ignored/ignored_only.txt"
    for path in (visible, hidden, project / "src/keep.log", project / "src/hidden.log"):
        path.write_text("needle")
    settings = {"hot_exit": False, "caret_blink": False, "plugins": False, "lsp": False,
                "git": False, "auto_complete": False, "file_dialogs": "builtin"}
    (config / "settings.json").write_text(json.dumps(settings))
    (config / "keybindings.json").write_text(json.dumps([
        {"keys": ["f5"], "command": "app.reload_config"},
        {"keys": ["f6"], "command": "app.refresh_folder"}]))
    environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
    log_path = work / "editor.log"
    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(project)], env=environment,
                                  stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))

            def search(where, name, count):
                keys("ctrl+shift+f", "text:needle", "Tab", "ctrl+a", f"text:{where}", "Return", "sleep:0.5")
                report = work / name
                keys("ctrl+shift+s", "ctrl+a", f"text:{report}", "Return")
                until(lambda: report.exists() and "files searched)" in report.read_text(), "Missing search report")
                text = report.read_text()
                assert f"{count} matches in {count} files" in text, text
                return text

            result = search(".", "filtered.txt", 2)
            assert "src/keep.log" in result and "visible/pick.txt" in result, result
            assert "ignored_only" not in result and "hidden.log" not in result, result
            search("ignored/ignored_only.txt", "explicit.txt", 1)
            print("ok   gitignore_search_and_explicit_file", flush=True)

            def pick(name):
                keys("ctrl+p", f"text:{name}", "sleep:0.4", "Return", "sleep:0.3", "Escape")

            def append(path, marker):
                expected = path.read_text() + marker
                keys("ctrl+End", f"text:{marker}", "ctrl+s")
                until(lambda: path.read_text() == expected, f"Wrong file chosen: {path}")

            def excluded(name, marker):
                pick("visible/pick.txt")
                pick(name)
                append(visible, marker)

            excluded("ignored_only", "I")
            pick("keep.log")
            append(project / "src/keep.log", "K")
            keys("ctrl+w")
            print("ok   gitignore_picker_and_nested_negation", flush=True)

            # Сохранение правил в редакторе перестраивает индекс без перезапуска.
            keys("ctrl+o", "ctrl+a", f"text:{ignore}", "Return", "sleep:0.3", "ctrl+a", "BackSpace", "ctrl+s", "sleep:0.4")
            pick("ignored_only")
            append(hidden, "S")
            keys("ctrl+w")
            keys("ctrl+o", "ctrl+a", f"text:{ignore}", "Return", "sleep:0.3", "ctrl+a", f"text:{rules}", "ctrl+s", "sleep:0.4")
            excluded("ignored_only", "R")
            print("ok   gitignore_save_rebuilds_index", flush=True)

            # Корень наблюдается деревом; вложенный нераскрытый каталог обновляется явно.
            ignore.write_text("")
            time.sleep(.5)
            pick("ignored_only")
            append(hidden, "W")
            keys("ctrl+w")
            ignore.write_text(rules)
            (project / "src/.gitignore").write_text("")
            keys("F6", "sleep:0.5")
            excluded("keep.log", "N")
            print("ok   gitignore_watcher_and_refresh", flush=True)

            settings["respect_gitignore"] = False
            (config / "settings.json").write_text(json.dumps(settings))
            keys("F5", "sleep:0.5")
            pick("ignored_only")
            append(hidden, "O")
            keys("ctrl+w")
            search(".", "unfiltered.txt", 4)
            settings["respect_gitignore"] = True
            (config / "settings.json").write_text(json.dumps(settings))
            keys("F5", "sleep:0.5")
            excluded("ignored_only", "E")
            assert hidden.read_text() == "needleSWO", hidden.read_text()
            print("ok   gitignore_setting_rebuilds_picker_and_search", flush=True)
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
