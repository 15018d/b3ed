#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Системные указатели границ: наведение, захват, оверлей и смена раскладки."""
import ctypes as c
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from plugin_packages import install_plugin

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


class CursorImage(c.Structure):
    _fields_ = [("x", c.c_short), ("y", c.c_short), ("width", c.c_ushort), ("height", c.c_ushort),
                ("xhot", c.c_ushort), ("yhot", c.c_ushort), ("serial", c.c_ulong),
                ("pixels", c.POINTER(c.c_ulong)), ("atom", c.c_ulong), ("name", c.c_char_p)]


x11, xtst, fixes = c.CDLL("libX11.so.6"), c.CDLL("libXtst.so.6"), c.CDLL("libXfixes.so.3")
x11.XOpenDisplay.argtypes = [c.c_char_p]
x11.XOpenDisplay.restype = c.c_void_p
x11.XDefaultRootWindow.argtypes = [c.c_void_p]
x11.XDefaultRootWindow.restype = c.c_ulong
x11.XGetInputFocus.argtypes = [c.c_void_p, c.POINTER(c.c_ulong), c.POINTER(c.c_int)]
x11.XTranslateCoordinates.argtypes = [c.c_void_p, c.c_ulong, c.c_ulong, c.c_int, c.c_int,
                                    c.POINTER(c.c_int), c.POINTER(c.c_int), c.POINTER(c.c_ulong)]
x11.XSync.argtypes = [c.c_void_p, c.c_int]
x11.XFree.argtypes = [c.c_void_p]
x11.XCloseDisplay.argtypes = [c.c_void_p]
xtst.XTestFakeMotionEvent.argtypes = [c.c_void_p, c.c_int, c.c_int, c.c_int, c.c_ulong]
xtst.XTestFakeButtonEvent.argtypes = [c.c_void_p, c.c_uint, c.c_int, c.c_ulong]
fixes.XFixesGetCursorImage.argtypes = [c.c_void_p]
fixes.XFixesGetCursorImage.restype = c.POINTER(CursorImage)
display = x11.XOpenDisplay(None)
assert display


def cursor():
    image = fixes.XFixesGetCursorImage(display)
    assert image
    try:
        data = image.contents
        return (data.width, data.height, data.xhot, data.yhot,
                tuple(data.pixels[index] & 0xFFFFFFFF for index in range(data.width * data.height)))
    finally:
        x11.XFree(image)


def origin():
    window, revert = c.c_ulong(), c.c_int()
    x11.XGetInputFocus(display, c.byref(window), c.byref(revert))
    assert window.value > 1
    x, y, child = c.c_int(), c.c_int(), c.c_ulong()
    x11.XTranslateCoordinates(display, window, x11.XDefaultRootWindow(display), 0, 0,
                              c.byref(x), c.byref(y), c.byref(child))
    return x.value, y.value


def move(x, y):
    ox, oy = origin()
    xtst.XTestFakeMotionEvent(display, -1, ox + x, oy + y, 0)
    x11.XSync(display, False)
    time.sleep(.08)


def button(down):
    xtst.XTestFakeButtonEvent(display, 1, int(down), 0)
    x11.XSync(display, False)
    time.sleep(.1)


def expect(shape):
    deadline = time.monotonic() + 5
    while cursor() != shape:
        assert time.monotonic() < deadline, "Unexpected system cursor"
        time.sleep(.02)


def find_vertical(x, expected, start, finish):
    for y in range(start, finish, 2):
        move(x, y)
        if cursor() == expected:
            return y
    raise AssertionError("Horizontal panel boundary was not found")


try:
    with tempfile.TemporaryDirectory(prefix="b3ed-resize-cursor-") as temporary:
        work = Path(temporary)
        project, config = work / "project", work / "config/b3ed"
        project.mkdir()
        config.mkdir(parents=True)
        install_plugin(config, "markdown")
        source = project / "notes.md"
        source.write_text("# Heading\n\nText for preview.\n")
        (config / "settings.json").write_text(json.dumps({"hot_exit": False, "caret_blink": False,
            "git": False, "lsp": False, "auto_complete": False, "terminal_shell": ["/bin/sh"]}))
        bindings = [("f6", "app.split_right"), ("f7", "app.split_down"), ("f8", "app.join_groups"),
                    ("f9", "terminal.toggle"), ("f10", "plugin.markdown.preview")]
        (config / "keybindings.json").write_text(json.dumps([
            {"keys": [key], "command": command} for key, command in bindings]))
        environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                           XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
        log_path = work / "editor.log"
        with log_path.open("w") as log:
            arguments = [str(project), str(source)] if native_tools else [str(source)]
            editor = subprocess.Popen([str(binary), "--no-session", *arguments],
                                      env=environment, stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
                move(600, 400)
                arrow = cursor()
                if native_tools:
                    move(261, 300)
                    horizontal = cursor()
                    assert horizontal != arrow, "Sidebar boundary kept the default pointer"
                    button(True)
                    move(360, 300)
                    expect(horizontal)
                    button(False)
                    keys("ctrl+b")
                    expect(arrow)
                    keys("ctrl+b")
                    expect(horizontal)
                    print("ok   resize_cursor_sidebar_drag_and_layout_change", flush=True)

                    button(True)
                    move(400, 300)
                    keys("ctrl+shift+p", "Escape")
                    move(500, 300)
                    button(False)
                    expect(arrow)
                    move(401, 300)
                    expect(horizontal)
                    button(True)
                    move(360, 300)
                    button(False)
                    print("ok   resize_cursor_overlay_cancels_active_resize", flush=True)

                    move(361, 650)
                    keys("ctrl+shift+p")
                    expect(arrow)
                    keys("Escape")
                    expect(horizontal)
                    move(1300, 850)
                    move(600, 650)
                    expect(arrow)
                    move(361, 650)
                    expect(horizontal)
                    print("ok   resize_cursor_overlay_and_window_leave", flush=True)

                keys("F6")
                move(781 if native_tools else 600, 300)
                horizontal = cursor()
                assert horizontal != arrow, "Column boundary kept the default pointer"
                keys("F7")
                vertical = None
                for y in range(300, 500, 2):
                    move(1000, y)
                    candidate = cursor()
                    if candidate not in (arrow, horizontal):
                        vertical = candidate
                        break
                assert vertical is not None, "Nested row boundary kept the default pointer"
                button(True)
                move(1000, 480)
                expect(vertical)
                button(False)
                move(1000, 600)
                expect(arrow)
                print("ok   resize_cursor_nested_splits_and_captured_direction", flush=True)

                keys("F8")
                if native_tools:
                    keys("F9")
                    terminal_y = find_vertical(1000, vertical, 450, 650)
                    button(True)
                    move(1000, terminal_y + 60)
                    expect(vertical)
                    button(False)
                    move(1000, 300)
                    expect(arrow)
                    keys("F9")
                    print("ok   resize_cursor_terminal", flush=True)
                keys("F10", "sleep:0.6")
                preview_x = None
                for x in range(450, 950, 2):
                    move(x, 400)
                    if cursor() == horizontal:
                        preview_x = x
                        break
                assert preview_x is not None, "Preview boundary did not switch to a column cursor"
                print("ok   resize_cursor_markdown_preview", flush=True)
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
