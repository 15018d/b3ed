#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Отмена перетаскивания вкладок: Escape, потеря фокуса, выделение и следующий жест."""
import ctypes as c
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
        assert time.monotonic() < deadline, "Tab drag did not reach the expected state"
        time.sleep(.02)


x11, xtst = c.CDLL("libX11.so.6"), c.CDLL("libXtst.so.6")
x11.XOpenDisplay.argtypes = [c.c_char_p]
x11.XOpenDisplay.restype = c.c_void_p
x11.XDefaultRootWindow.argtypes = [c.c_void_p]
x11.XDefaultRootWindow.restype = c.c_ulong
x11.XGetInputFocus.argtypes = [c.c_void_p, c.POINTER(c.c_ulong), c.POINTER(c.c_int)]
x11.XSetInputFocus.argtypes = [c.c_void_p, c.c_ulong, c.c_int, c.c_ulong]
x11.XTranslateCoordinates.argtypes = [c.c_void_p, c.c_ulong, c.c_ulong, c.c_int, c.c_int,
                                    c.POINTER(c.c_int), c.POINTER(c.c_int), c.POINTER(c.c_ulong)]
x11.XSync.argtypes = [c.c_void_p, c.c_int]
x11.XCloseDisplay.argtypes = [c.c_void_p]
xtst.XTestFakeMotionEvent.argtypes = [c.c_void_p, c.c_int, c.c_int, c.c_int, c.c_ulong]
xtst.XTestFakeButtonEvent.argtypes = [c.c_void_p, c.c_uint, c.c_int, c.c_ulong]
display = x11.XOpenDisplay(None)
assert display


def position():
    window, revert = c.c_ulong(), c.c_int()
    x11.XGetInputFocus(display, c.byref(window), c.byref(revert))
    assert window.value > 1, "Editor has no input focus"
    x, y, child = c.c_int(), c.c_int(), c.c_ulong()
    x11.XTranslateCoordinates(display, window, x11.XDefaultRootWindow(display), 0, 0,
                              c.byref(x), c.byref(y), c.byref(child))
    return window.value, x.value, y.value


def sync():
    x11.XSync(display, False)
    time.sleep(.1)


def move(x, y):
    _, ox, oy = position()
    xtst.XTestFakeMotionEvent(display, -1, ox + x, oy + y, 0)
    sync()


def button(down, number=1):
    xtst.XTestFakeButtonEvent(display, number, int(down), 0)
    sync()


def begin_drag(x=120, y=52, target=(1150, 400)):
    move(x, y)
    button(True)
    if target:
        move(*target)


def cycle_focus():
    window, _, _ = position()
    x11.XSetInputFocus(display, 0, 0, 0)
    sync()
    x11.XSetInputFocus(display, window, 2, 0)
    sync()


try:
    with tempfile.TemporaryDirectory(prefix="b3ed-tab-drag-") as temporary:
        work = Path(temporary)
        config = work / "config/b3ed"
        config.mkdir(parents=True)
        (config / "settings.json").write_text(json.dumps({"hot_exit": False, "plugins": False,
            "git": False, "lsp": False, "auto_complete": False, "caret_blink": False, "file_dialogs": "builtin"}))
        (config / "keybindings.json").write_text(json.dumps([
            {"keys": ["f8"], "command": "app.join_groups"}]))
        a, b = work / "a.txt", work / "b.txt"
        a.write_text("aa")
        b.write_text("bb")
        environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                           XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
        log_path = work / "editor.log"
        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(a), str(b)], env=environment,
                                      stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
                begin_drag()
                keys("ctrl+shift+p")
                move(1100, 410)
                button(False)
                keys("Escape", "ctrl+1", "alt+2", "ctrl+End", "text:C", "ctrl+s")
                until(lambda: b.read_text() == "bbC")
                assert a.read_text() == "aa", a.read_text()
                keys("ctrl+a", "text:bb", "ctrl+s")
                until(lambda: b.read_text() == "bb")
                print("ok   tab_drag_opening_palette_cancels_background_drop", flush=True)
                keys("alt+2", "ctrl+a")
                begin_drag()
                keys("Escape")
                # Движение после Escape не должно возобновлять перетаскивание.
                move(1100, 410)
                button(False)
                keys("ctrl+1", "alt+2", "text:X", "ctrl+s")
                until(lambda: b.read_text() == "X")
                assert a.read_text() == "aa", a.read_text()
                print("ok   tab_drag_escape_preserves_group_and_selection", flush=True)

                keys("ctrl+a", "text:bb", "ctrl+s")
                keys("drag:120,52,1150,400", "sleep:0.3", "ctrl+1", "ctrl+End", "text:L", "ctrl+s",
                     "ctrl+2", "ctrl+End", "text:R", "ctrl+s")
                until(lambda: a.read_text() == "aaL" and b.read_text() == "bbR")
                keys("F8")
                print("ok   tab_drag_new_gesture_still_creates_a_split", flush=True)

                begin_drag(target=(5, 52))
                keys("Escape")
                button(False)
                keys("alt+1", "ctrl+End", "text:O", "ctrl+s")
                until(lambda: a.read_text() == "aaLO")
                assert b.read_text() == "bbR", b.read_text()
                print("ok   tab_drag_escape_preserves_tab_order", flush=True)

                begin_drag()
                cycle_focus()
                move(1100, 410)
                button(False)
                keys("ctrl+1", "alt+2", "ctrl+End", "text:F", "ctrl+s")
                until(lambda: b.read_text() == "bbRF")
                assert a.read_text() == "aaLO", a.read_text()
                print("ok   tab_drag_window_blur_cancels_active_gesture", flush=True)

                begin_drag(target=None)
                cycle_focus()
                move(1150, 400)
                button(False)
                keys("ctrl+1", "alt+2", "ctrl+End", "text:P", "ctrl+s")
                until(lambda: b.read_text() == "bbRFP")
                assert a.read_text() == "aaLO", a.read_text()
                print("ok   tab_drag_window_blur_cancels_pending_press", flush=True)
                expected_b = "bbRFP"
                for number, marker in ((2, "M"), (3, "T")):
                    begin_drag()
                    button(True, number)
                    button(False, number)
                    move(1100, 410)
                    keys("Escape")
                    button(False)
                    keys("ctrl+1", "alt+2", "ctrl+End", f"text:{marker}", "ctrl+s")
                    expected_b += marker
                    until(lambda: b.read_text() == expected_b)
                    assert a.read_text() == "aaLO", a.read_text()
                    print(f"ok   tab_drag_secondary_button_{number}_cannot_drop_or_steal_capture", flush=True)
                # Сравниваем одинаковое выделение с дополнительной кнопкой и без неё.
                original = "abcdefghijklmnopqrstuvwxyz" * 3
                keys("alt+1", "ctrl+a", f"text:{original}", "ctrl+s")
                until(lambda: a.read_text() == original)
                begin_drag(x=75, y=86, target=(180, 86))
                move(300, 86)
                button(False)
                keys("text:Z", "ctrl+s")
                until(lambda: "Z" in a.read_text())
                selected_long = a.read_text()
                assert len(selected_long) < len(original), selected_long
                keys("ctrl+z", "ctrl+s")
                until(lambda: a.read_text() == original)
                begin_drag(x=75, y=86, target=(180, 86))
                button(True, 2)
                button(False, 2)
                move(300, 86)
                button(False)
                keys("text:Z", "ctrl+s")
                until(lambda: a.read_text() == selected_long)
                print("ok   text_drag_secondary_button_preserves_selection_until_left_release", flush=True)

                keys("ctrl+z", "ctrl+s")
                until(lambda: a.read_text() == original)
                begin_drag(x=75, y=86, target=(180, 86))
                button(False)
                keys("text:Q", "ctrl+s")
                until(lambda: "Q" in a.read_text())
                selected_short = a.read_text()
                assert len(selected_short) < len(original), selected_short
                keys("ctrl+z", "ctrl+s")
                until(lambda: a.read_text() == original)
                begin_drag(x=75, y=86, target=(180, 86))
                cycle_focus()
                move(300, 86)
                button(False)
                keys("text:Q", "ctrl+s")
                until(lambda: a.read_text() == selected_short)
                print("ok   text_drag_window_blur_freezes_selection_without_late_drag", flush=True)
                for interrupt in (("ctrl+shift+p", "Escape"), ("alt+2",)):
                    keys("ctrl+a", f"text:{original}", "ctrl+s")
                    until(lambda: a.read_text() == original)
                    begin_drag(x=75, y=86, target=(180, 86))
                    keys(*interrupt)
                    move(300, 86)
                    button(False)
                    keys("alt+1", "text:Q", "ctrl+s")
                    until(lambda: a.read_text() == selected_short)
                    reason = "overlay" if len(interrupt) == 2 else "hidden_view"
                    print(f"ok   text_drag_{reason}_cancels_late_selection_changes", flush=True)

                third = work / "c.txt"
                third.write_text("cc")
                keys("alt+2", "ctrl+o", "ctrl+a", f"text:{third}", "Return", "sleep:0.4")
                keys("alt+1")
                begin_drag(x=30)
                keys("ctrl+w")
                move(1100, 410)
                button(False)
                keys("ctrl+1", "alt+1", "ctrl+End", "text:N", "ctrl+s")
                until(lambda: b.read_text() == expected_b + "N")
                assert third.read_text() == "cc", third.read_text()
                print("ok   tab_drag_closing_source_cannot_move_another_tab", flush=True)
                keys("ctrl+q")
                assert editor.wait(timeout=10) == 0, log_path.read_text()
                output = log_path.read_text()
                assert "Sanitizer" not in output and "runtime error:" not in output, output
            except BaseException:
                print(log_path.read_text(), file=sys.stderr)
                raise
            finally:
                button(False)
                if editor.poll() is None:
                    editor.kill()
                    editor.wait()
finally:
    x11.XCloseDisplay(display)
