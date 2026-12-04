#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Настоящие пиксели меток: режимы, выделения, языки, перенос и прокрутка."""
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
native_tools = '"syntax_highlighting"' in subprocess.check_output(
    [str(binary), "--print-default-settings"], text=True)


def keys(*steps):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)


def markers(minimum=0):
    args = ["count", "0", "50", "1200", "650", "13E927", str(minimum)]
    if minimum == 0:
        args = ["absent", *args[1:-1]]
    subprocess.run([sys.executable, str(here / "xpixels.py"), *args], check=True)


with tempfile.TemporaryDirectory(prefix="b3ed-whitespace-") as temporary:
    root = Path(temporary)
    config = root / "config/b3ed"
    (config / "themes").mkdir(parents=True)
    (config / "themes/probe.json").write_text(json.dumps({"base": "dark", "colors": {"whitespace": "#13E927"}}))
    settings = {"hot_exit": False, "caret_blink": False, "font_face": "DejaVu Sans Mono", "font_size": 15,
                "color_theme": "themes/probe.json", "lsp": False, "git": False, "plugins": False,
                "auto_complete": False, "file_dialogs": "builtin", "draw_white_space": "none",
                "[make]": {"draw_white_space": "all"}}

    def configure(**values):
        settings.update(values)
        (config / "settings.json").write_text(json.dumps(settings))

    configure()
    (config / "keybindings.json").write_text(json.dumps([
        {"keys": ["f5"], "command": "app.reload_config"},
        {"keys": ["f6"], "command": "editor.toggle_whitespace"}]))
    source = "aa bb\tcc  \n    gamma\tend  \n\té🙂 x \t \n"
    files = {"sample.txt": source, "Makefile": "all:\n\t@echo hello  \n",
             "wrap.txt": "aaa " * 400 + "\tend  \n", "scroll.txt": "a" * 200 + "\t  x\t  \n", "empty.txt": ""}
    for name, text in files.items():
        (root / name).write_text(text)

    def open_file(name):
        keys("ctrl+o", "ctrl+a", "text:" + str(root / name), "Return", "sleep:0.4")

    environment = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"),
                       XDG_STATE_HOME=str(root / "state"), XDG_DATA_HOME=str(root / "data"))
    with (root / "editor.log").open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(root / "sample.txt")],
                                  env=environment, stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            markers()
            keys("F6", "sleep:0.3")
            markers(20)
            keys("F6", "sleep:0.3")
            markers()
            print("ok   whitespace_toggle", flush=True)

            configure(draw_white_space="selection")
            keys("F5", "sleep:0.5", "ctrl+Home", "shift+Right", "shift+Right")
            markers()
            keys("ctrl+Home", "Right", "Right", "shift+Right", "sleep:0.2")
            markers(1)
            keys("ctrl+d", "sleep:0.2")
            markers(5)
            keys("ctrl+Home", "sleep:0.2")
            markers()
            keys("Down", "Down", "shift+Right", "sleep:0.2")
            markers(4)
            print("ok   whitespace_selection_multicursor_and_unicode", flush=True)

            keys("ctrl+a", "ctrl+c", "ctrl+v", "ctrl+s")
            assert (root / "sample.txt").read_text() == source
            keys("ctrl+z", "ctrl+s")
            assert (root / "sample.txt").read_text() == source
            print("ok   whitespace_copy_save_undo_preserve_bytes", flush=True)

            configure(draw_white_space="none")
            keys("F5", "sleep:0.4")
            open_file("Makefile")
            markers(4 if native_tools else 0)
            open_file("sample.txt")
            keys("ctrl+Home", "sleep:0.2")
            markers()
            print("ok   whitespace_language_override" if native_tools else
                  "ok   whitespace_named_format_stays_plain", flush=True)

            configure(draw_white_space="all", word_wrap=True)
            keys("F5", "sleep:0.4")
            open_file("wrap.txt")
            keys("ctrl+Home", "sleep:0.2")
            markers(150)
            keys("ctrl+End", "sleep:0.2")
            markers(4)
            print("ok   whitespace_soft_wrap", flush=True)

            configure(word_wrap=False, tab_size=16, detect_indentation=False)
            keys("F5", "sleep:0.4")
            open_file("scroll.txt")
            keys("ctrl+Home", "sleep:0.2")
            markers()
            keys("End", "sleep:0.2")
            markers(8)
            open_file("empty.txt")
            markers()
            print("ok   whitespace_horizontal_scroll_wide_tabs_and_empty_file", flush=True)

            open_file("sample.txt")
            markers(20)
            keys("ctrl+shift+p", "text:Toggle Whitespace", "Return", "sleep:0.3")
            markers()
            keys("ctrl+shift+p", "text:Toggle Whitespace", "Return", "sleep:0.3")
            markers(20)
            assert json.loads((config / "settings.json").read_text())["draw_white_space"] == "all"
            print("ok   whitespace_palette_toggle_keeps_saved_settings", flush=True)

            keys("ctrl+q")
            editor.wait(timeout=8)
            assert editor.returncode == 0
        except BaseException:
            log.flush()
            print((root / "editor.log").read_text(), file=sys.stderr)
            raise
        finally:
            if editor.poll() is None:
                editor.terminate()
                editor.wait(timeout=8)
    diagnostic = (root / "editor.log").read_text()
    assert "Sanitizer" not in diagnostic and "runtime error:" not in diagnostic, diagnostic
