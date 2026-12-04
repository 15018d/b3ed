#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Работники проектных служб запускаются по запросу и переиспользуются."""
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
        assert time.monotonic() < deadline, "Service did not reach the expected state"
        time.sleep(.02)


with tempfile.TemporaryDirectory(prefix="b3ed-service-startup-") as temporary:
    work = Path(temporary)
    config = work / "config/b3ed"
    config.mkdir(parents=True)
    probe = work / "plain.txt"
    baseline = "plain needle\n"
    probe.write_text(baseline)
    first, second = work / "first", work / "second"
    first.mkdir()
    second.mkdir()
    (first / "indexed.txt").write_text("from first\n")
    (first / "old-only.txt").write_text("old\n")
    (second / "indexed.txt").write_text("from second\n")
    git_environment = dict(os.environ, GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)
    for arguments in (["init", "-q", "--template="], ["add", "."],
                      ["-c", "user.name=E2E", "-c", "user.email=e2e@example.com",
                       "-c", "commit.gpgsign=false", "commit", "-qm", "Initial"]):
        subprocess.run(["git", "-C", str(first), *arguments], env=git_environment, check=True)
    settings = {"hot_exit": False, "caret_blink": False, "plugins": False,
                "lsp": False, "git": True, "auto_complete": False, "file_dialogs": "builtin"}
    settings_file = config / "settings.json"
    settings_file.write_text(json.dumps(settings))
    (config / "keybindings.json").write_text(json.dumps([
        {"keys": ["f6"], "command": "app.open_folder"},
        {"keys": ["f7"], "command": "app.close_folder"},
        {"keys": ["f9"], "command": "app.reload_config"}]))
    environment = dict(git_environment, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"),
                       B3ED_LOG="debug")
    log_path = work / "editor.log"

    def workers(index=0, search=0, git=0):
        output = log_path.read_text()
        for marker, expected in (("file index: worker started", index),
                                 ("project search: worker started", search),
                                 ("git: worker started", git), ("syntax: parser worker started", 0)):
            assert output.count(marker) == expected, (marker, expected, output)

    def configure_git(enabled):
        settings["git"] = enabled
        settings_file.write_text(json.dumps(settings))
        keys("F9")

    def open_folder(path):
        keys("F6", "ctrl+a", "text:" + str(path) + "/", "Return", "sleep:0.3")

    def open_file(name):
        keys("ctrl+p", "text:" + name, "sleep:0.4", "Return", "sleep:0.2")

    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(probe)],
                                  env=environment, stdout=log, stderr=subprocess.STDOUT)
        try:
            until(lambda: "startup: first frame" in log_path.read_text() or editor.poll() is not None)
            assert editor.poll() is None, log_path.read_text()
            keys("ctrl+End", "text:CHECK", "ctrl+s")
            until(lambda: probe.read_text() == baseline + "CHECK")
            keys("ctrl+z", "ctrl+s")
            until(lambda: probe.read_text() == baseline)
            open_file("plain.txt")
            keys("ctrl+f", "text:needle", "Escape")
            workers()
            print("ok   plain_editing_and_navigation_without_project_workers", flush=True)

            for _ in range(2):
                keys("ctrl+shift+f", "ctrl+a", "text:needle", "Return", "sleep:0.5",
                     "F4", "sleep:0.2", "text:FOUND", "ctrl+s")
                until(lambda: probe.read_text() == "plain FOUND\n")
                keys("ctrl+z", "ctrl+s")
                until(lambda: probe.read_text() == baseline)
                workers(search=1)
            print("ok   project_search_worker_starts_on_demand_and_is_reused", flush=True)

            configure_git(False)
            open_folder(first)
            workers(search=1)
            configure_git(True)
            until(lambda: "git: worker started" in log_path.read_text())
            workers(search=1, git=1)
            print("ok   disabled_git_and_unrequested_index_do_not_start_workers", flush=True)

            open_file("indexed.txt")
            keys("ctrl+End", "text:MARK-FIRST", "ctrl+s")
            until(lambda: (first / "indexed.txt").read_text() == "from first\nMARK-FIRST")
            keys("ctrl+w")
            open_file("plain.txt")
            workers(index=1, search=1, git=1)

            keys("F7", "ctrl+p", "text:old-only.txt", "sleep:0.3", "Return", "Escape",
                 "ctrl+End", "text:C", "ctrl+s")
            until(lambda: probe.read_text() == baseline + "C")
            assert (first / "old-only.txt").read_text() == "old\n"
            open_folder(second)
            open_file("indexed.txt")
            keys("ctrl+End", "text:MARK-SECOND", "ctrl+s")
            until(lambda: (second / "indexed.txt").read_text() == "from second\nMARK-SECOND")
            assert (first / "indexed.txt").read_text() == "from first\nMARK-FIRST"
            workers(index=1, search=1, git=1)
            print("ok   file_index_reuses_worker_and_discards_the_closed_folder", flush=True)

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
