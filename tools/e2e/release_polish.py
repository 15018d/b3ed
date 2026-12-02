#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Пустое окно, явное закрытие с правками и сравнение с диском."""
from contextlib import contextmanager
import ctypes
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


def until(predicate, message):
    deadline = time.monotonic() + 6
    while not predicate():
        assert time.monotonic() < deadline, message
        time.sleep(.025)


x11 = ctypes.CDLL("libX11.so.6")
x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XGetInputFocus.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_int)]
x11.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
x11.XInternAtom.restype = ctypes.c_ulong
x11.XGetWindowProperty.argtypes = [
    ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_long, ctypes.c_long, ctypes.c_int,
    ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_int),
    ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_void_p),
]
x11.XFree.argtypes = [ctypes.c_void_p]
x11.XCloseDisplay.argtypes = [ctypes.c_void_p]


def title():
    display = x11.XOpenDisplay(None)
    window, revert = ctypes.c_ulong(), ctypes.c_int()
    x11.XGetInputFocus(display, ctypes.byref(window), ctypes.byref(revert))
    name = ctypes.c_void_p()
    try:
        if window.value <= 1:
            return ""
        prop = x11.XInternAtom(display, b"_NET_WM_NAME", False)
        kind, count, remaining, fmt = ctypes.c_ulong(), ctypes.c_ulong(), ctypes.c_ulong(), ctypes.c_int()
        x11.XGetWindowProperty(display, window, prop, 0, 4096, False, 0, ctypes.byref(kind),
                               ctypes.byref(fmt), ctypes.byref(count), ctypes.byref(remaining), ctypes.byref(name))
        return ctypes.string_at(name, count.value).decode("utf-8") if name else ""
    finally:
        if name:
            x11.XFree(name)
        x11.XCloseDisplay(display)


def has_banner(x, y, height):
    return subprocess.run([sys.executable, str(here / "xpixels.py"), "count",
                           str(x), str(y), "2", str(height), "E0B060", "16"],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0


@contextmanager
def editor(work, *paths):
    config = work / "config/b3ed"
    config.mkdir(parents=True)
    (config / "settings.json").write_text(json.dumps({
        "auto_save": "off", "hot_exit": False, "plugins": False, "git": False, "lsp": False,
        "color_theme": "dark", "file_dialogs": "builtin", "caret_blink": False,
    }))
    environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
    log_path = work / "editor.log"
    with log_path.open("w") as log:
        process = subprocess.Popen([str(binary), "--no-session", *map(str, paths)],
                                   env=environment, stdout=log, stderr=subprocess.STDOUT)
        try:
            until(lambda: "b3ed" in title(), "Editor did not open")
            yield
            keys("ctrl+q")
            assert process.wait(timeout=10) == 0
            assert "Sanitizer" not in log_path.read_text()
        except BaseException:
            print(log_path.read_text())
            raise
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=8)


with tempfile.TemporaryDirectory(prefix="b3ed-release-ui-") as directory:
    work = Path(directory)
    with editor(work / "welcome"):
        assert title() == "b3ed"
        keys("Tab", "Return")
        until(lambda: "untitled" in title(), "Opening the first action with the keyboard failed")
        keys("ctrl+w")
        until(lambda: title() == "b3ed", "Empty window was not restored")
        keys("drag:535,332,535,332")
        until(lambda: "untitled" in title(), "Opening the first action with the mouse failed")
    print("ok   welcome_actions", flush=True)

    source = work / "source.txt"
    source.write_text("disk")
    with editor(work / "close", source):
        until(lambda: source.name in title(), "The file did not open")
        keys("End", "text:local", "ctrl+w", "Escape", "ctrl+w", "ctrl+w", "Escape", "ctrl+s")
        until(lambda: source.read_text() == "disklocal", "Cancelling close lost unsaved text")
        keys("End", "text:save", "ctrl+w", "Down", "Return")
        until(lambda: title() == "b3ed", "The tab did not close after Save")
        assert source.read_text() == "disklocalsave"
        keys("ctrl+n", "text:unnamed", "ctrl+w", "Down", "Return", "Escape")
        assert "untitled" in title()
        destination = work / "renamed.txt"
        keys("ctrl+w", "Down", "Return", "ctrl+a", f"text:{destination}", "Return")
        until(lambda: destination.exists() and destination.read_text() == "unnamed", "Save As did not publish")
        until(lambda: title() == "b3ed", "The tab did not close after Save As")
    print("ok   close_confirm_cancel_and_save", flush=True)

    other = work / "other.txt"
    other.write_text("other")
    with editor(work / "close-all", source, other):
        until(lambda: other.name in title(), "The active file did not open")
        keys("End", "text:2", "ctrl+Tab")
        until(lambda: source.name in title(), "Switching tabs failed")
        keys("End", "text:1", "ctrl+shift+w", "Tab", "Return")
        until(lambda: title() == "b3ed", "The tabs did not close after Save All")
        assert source.read_text() == "disklocalsave1"
        assert other.read_text() == "other2"
    print("ok   close_all_confirm_save", flush=True)

    source.write_text("disk\n")
    with editor(work / "compare", source):
        until(lambda: source.name in title(), "The file did not open")
        keys("ctrl+Home", "text:local-")
        source.write_text("external\n")
        until(lambda: has_banner(0, 68, 34), "The disk conflict banner did not appear")
        time.sleep(12.1)
        assert has_banner(0, 68, 34), "The disk conflict banner disappeared"
        keys("drag:1100,84,1100,84")
        until(lambda: "Compare with Disk" in title(), "The comparison did not open")
        keys("ctrl+a", "ctrl+c", "ctrl+n", "ctrl+v", "ctrl+s", "ctrl+a",
             f"text:{work / 'result.txt'}", "Return")
        exported = work / "result.txt"
        until(exported.exists, "The comparison output could not be copied")
        assert "-external\n+local-disk\n" in exported.read_text()
        assert source.read_text() == "external\n"
        keys("ctrl+w", "ctrl+w", "ctrl+w", "Down", "Down", "Return")
        until(lambda: title() == "b3ed", "The source did not close after explicit discard")
    print("ok   disk_conflict_persistent_comparison", flush=True)
