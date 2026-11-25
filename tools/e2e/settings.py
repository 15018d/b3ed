#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Настройки меняют только затронутые опции и виды; ручные переключатели сохраняются."""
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


def wait_for(predicate):
    deadline = time.monotonic() + 5
    while not predicate():
        assert time.monotonic() < deadline, "Editor did not reach the expected state"
        time.sleep(.02)


with tempfile.TemporaryDirectory(prefix="b3ed-settings-") as temporary:
    root = Path(temporary)
    config = root / "config/b3ed"
    config.mkdir(parents=True)
    settings = {"hot_exit": False, "lsp": False, "git": False, "plugins": False,
                "caret_blink": False, "auto_complete": False, "file_dialogs": "builtin",
                "word_wrap": False, "draw_white_space": "none", "detect_indentation": False}

    def configure(**changes):
        settings.update(changes)
        (config / "settings.json").write_text(json.dumps(settings))

    configure()
    bindings = [{"keys": ["f5"], "command": "app.reload_config"},
                {"keys": ["f6"], "command": "editor.toggle_whitespace"},
                {"keys": ["f7"], "command": "editor.toggle_word_wrap"},
                {"keys": ["f4"], "command": "app.toggle_auto_save"},
                {"keys": ["f2"], "command": "app.split_right"},
                {"keys": ["f11"], "command": "app.focus_group", "args": {"direction": "left"}},
                {"keys": ["f12"], "command": "app.focus_group", "args": {"direction": "right"}}]
    for key, context, letter in [("f8", "word_wrap", "w"), ("f9", "whitespace_visible", "s")]:
        for enabled in (False, True):
            bindings.append({"keys": [key], "command": "editor.insert", "args": {"text": letter + str(int(enabled))},
                             "context": [{"key": context, "operand": enabled}]})
    (config / "keybindings.json").write_text(json.dumps(bindings))
    for name in ("plain.txt", "python.py"):
        (root / name).write_text("")
    current = root / "plain.txt"

    def probe(wrap, whitespace):
        expected = f"w{int(wrap)}s{int(whitespace)}"
        keys("ctrl+a", "BackSpace", "F8", "F9", "ctrl+s")
        wait_for(lambda: current.read_text() == expected)

    def open_file(name):
        global current
        keys("ctrl+o", "ctrl+a", "text:" + str(root / name), "Return")
        current = root / name

    environment = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"),
                       XDG_STATE_HOME=str(root / "state"), XDG_DATA_HOME=str(root / "data"))
    with (root / "editor.log").open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(current)], env=environment,
                                  stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            probe(False, False)
            keys("F6", "F7")
            probe(True, True)
            configure(auto_save_delay=200)
            keys("F5")
            probe(True, True)
            print("ok   settings_unrelated_reload_preserves_view_toggles", flush=True)

            keys("ctrl+shift+p", "text:Toggle Auto Save", "Return")
            wait_for(lambda: json.loads((config / "settings.json").read_text()).get("auto_save") == "after_delay")
            probe(True, True)
            keys("F4")
            wait_for(lambda: json.loads((config / "settings.json").read_text()).get("auto_save") == "off")
            print("ok   settings_auto_save_toggle_preserves_view_toggles", flush=True)

            configure(caret_blink=True, scroll_margin=5, tab_size=2)
            keys("F5")
            probe(True, True)
            keys("ctrl+End", "Tab", "ctrl+s")
            wait_for(lambda: current.read_text() == "w1s1  ")
            print("ok   settings_partial_editor_update_preserves_other_options", flush=True)

            configure(**{"[python]": {"word_wrap": True}})
            keys("F5")
            probe(True, True)
            print("ok   settings_other_language_update_preserves_plain_view", flush=True)

            configure(word_wrap=True)
            keys("F5")
            probe(True, True)
            configure(word_wrap=False)
            keys("F5")
            probe(False, True)
            configure(draw_white_space="all")
            keys("F5")
            probe(False, True)
            configure(draw_white_space="none")
            keys("F5")
            probe(False, False)
            print("ok   settings_explicit_changes_advance_configuration_snapshot", flush=True)

            open_file("python.py")
            probe(True, False)
            keys("F6", "F7")
            probe(False, True)
            open_file("plain.txt")
            probe(False, False)
            configure(**{"[python]": {"word_wrap": False, "draw_white_space": "all"}})
            keys("F5")
            probe(False, False)
            open_file("python.py")
            probe(False, True)
            configure(**{"[python]": {"word_wrap": True, "draw_white_space": "none"}})
            keys("F5")
            probe(True, False)
            print("ok   settings_only_affected_language_views_change", flush=True)

            open_file("plain.txt")
            keys("F6", "F7", "F2")
            probe(False, False)
            keys("F11")
            probe(True, True)
            configure(scroll_margin=2, auto_save_delay=300)
            keys("F5")
            probe(True, True)
            keys("F12")
            probe(False, False)
            print("ok   settings_split_views_keep_independent_overrides", flush=True)

            keys("ctrl+q")
            editor.wait(timeout=8)
            assert editor.returncode == 0
        except BaseException:
            log.flush()
            print((root / "editor.log").read_text(), file=sys.stderr)
            print("Current file:", current.read_text(), file=sys.stderr)
            raise
        finally:
            if editor.poll() is None:
                editor.terminate()
                editor.wait(timeout=8)
    diagnostics = (root / "editor.log").read_text()
    assert "Sanitizer" not in diagnostics and "runtime error:" not in diagnostics, diagnostics
