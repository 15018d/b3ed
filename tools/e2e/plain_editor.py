#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Чистые настройки: буквальный ввод известных форматов, сплиты и hot exit."""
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
        assert time.monotonic() < deadline, "Plain editor did not reach the expected state"
        time.sleep(.02)


with tempfile.TemporaryDirectory(prefix="b3ed-plain-editor-") as temporary:
    work = Path(temporary)
    config = work / "config/b3ed"
    project = work / "project"
    project.mkdir()
    (project / ".git").mkdir()
    programs = work / "programs"
    programs.mkdir()
    invoked = work / "invoked"
    # При ошибочном запуске инструмент оставляет свидетельство и сразу выходит.
    for name in ("git", "clangd", "pyright-langserver", "vscode-json-language-server"):
        script = programs / name
        script.write_text('#!/bin/sh\nprintf "%s\\n" "$0" >> "$B3ED_PLAIN_INVOKED"\nexit 1\n')
        script.chmod(0o755)
    cases = [
        ("source.cpp", "if (ready) {", ("Return", "text:("), "if (ready) {\n("),
        ("README.md", "- item", ("Tab",), "- item  "),
        ("source.py", "if ready:", ("Return", "text:x"), "if ready:\nx"),
        ("view.xml", "<root", ("text:>", "Return", "text:x"), "<root>\nx"),
        ("data.json", "{}", ("Left", "Return"), "{\n}"),
    ]
    for name, initial, _, _ in cases:
        (project / name).write_text(initial)
    environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"),
                       PATH=str(programs) + os.pathsep + os.environ["PATH"],
                       B3ED_PLAIN_INVOKED=str(invoked), B3ED_LOG="debug")
    session_file = work / "state/b3ed/sessions/no-folder/session.json"

    def check_defaults(log_path):
        output = log_path.read_text()
        for marker in ("syntax: parser worker started", "file index: worker started",
                       "project search: worker started", "git: worker started", "lsp: started"):
            assert marker not in output, output
        assert not invoked.exists(), invoked.read_text() if invoked.exists() else ""
        assert not (config / "settings.json").exists()
        assert not (config / "plugins").exists()
        assert "Sanitizer" not in output and "runtime error:" not in output, output

    def run(name, arguments, action, restoring=False):
        log_path = work / (name + ".log")
        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), *map(str, arguments)], env=environment,
                                      stdout=log, stderr=subprocess.STDOUT)
            try:
                until(lambda: "startup: first frame" in log_path.read_text() or editor.poll() is not None)
                assert editor.poll() is None, log_path.read_text()
                if restoring:
                    until(lambda: "session restored:" in log_path.read_text())
                keys("sleep:0.3")
                check_defaults(log_path)
                action()
                check_defaults(log_path)
                keys("ctrl+q")
                assert editor.wait(timeout=10) == 0, log_path.read_text()
                check_defaults(log_path)
            except BaseException:
                print(log_path.read_text(), file=sys.stderr)
                raise
            finally:
                if editor.poll() is None:
                    editor.terminate()
                    editor.wait(timeout=10)

    def edit():
        for index, (name, _, steps, expected) in enumerate(cases, 1):
            keys(f"alt+{index}", "ctrl+End", *steps, "ctrl+s")
            until(lambda: (project / name).read_text() == expected)
        print("ok   plain_known_formats_keep_literal_typing_and_Tab", flush=True)
        markdown = project / "README.md"
        keys("alt+2", "ctrl+z", "ctrl+End", "Return", "ctrl+s")
        until(lambda: markdown.read_text() == "- item\n")
        print("ok   plain_Markdown_Enter_does_not_continue_lists", flush=True)
        source = project / "source.cpp"
        keys("alt+1", "ctrl+Home", "ctrl+f", "text:ready", "Escape", "text:FOUND", "ctrl+s")
        expected = "if (FOUND) {\n("
        until(lambda: source.read_text() == expected)
        print("ok   plain_find_and_replace_selection", flush=True)
        keys("ctrl+backslash", "ctrl+End", "text:SHARED", "ctrl+s")
        until(lambda: source.read_text() == expected + "SHARED")
        keys("ctrl+1", "ctrl+z", "ctrl+s")
        until(lambda: source.read_text() == expected)
        print("ok   plain_splits_share_text_and_undo", flush=True)
        keys("alt+2", "ctrl+End", "text:DRAFT")
        assert markdown.read_text() == "- item\n"

    run("editing", [project / case[0] for case in cases], edit)
    saved = json.loads(session_file.read_text())
    assert len(saved["groups"]) == 2, saved
    assert len(saved["buffers"]) == len(cases), saved
    assert any(buffer.get("unsaved") for buffer in saved["buffers"]), saved

    def restore():
        markdown = project / "README.md"
        assert markdown.read_text() == "- item\n"
        keys("ctrl+1", "alt+2", "ctrl+s")
        until(lambda: markdown.read_text() == "- item\nDRAFT")
        keys("ctrl+z", "ctrl+s")
        until(lambda: markdown.read_text() == "- item\n")
        keys("ctrl+shift+z", "ctrl+s")
        until(lambda: markdown.read_text() == "- item\nDRAFT")
        print("ok   plain_hot_exit_restores_unsaved_text_and_undo", flush=True)
        source = project / "source.cpp"
        keys("ctrl+2", "ctrl+End", "text:RESTORED", "ctrl+s")
        until(lambda: source.read_text() == "if (FOUND) {\n(RESTORED")
        print("ok   plain_session_restores_files_and_splits_without_services", flush=True)

    run("restore", [], restore, restoring=True)
