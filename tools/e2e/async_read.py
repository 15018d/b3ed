#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Задержанное чтение: открытие, Revert, внешние изменения и отмена."""
import ctypes as c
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
    print("skip async_read: the controlled read shim requires Linux")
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
        assert time.monotonic() < deadline, "Async read did not reach the expected state"
        time.sleep(.01)


def title():
    x = c.CDLL("libX11.so.6")
    x.XOpenDisplay.argtypes = [c.c_char_p]
    x.XOpenDisplay.restype = c.c_void_p
    x.XGetInputFocus.argtypes = [c.c_void_p, c.POINTER(c.c_ulong), c.POINTER(c.c_int)]
    x.XInternAtom.argtypes = [c.c_void_p, c.c_char_p, c.c_int]
    x.XInternAtom.restype = c.c_ulong
    x.XGetWindowProperty.argtypes = [c.c_void_p, c.c_ulong, c.c_ulong, c.c_long, c.c_long,
                                    c.c_int, c.c_ulong, c.POINTER(c.c_ulong), c.POINTER(c.c_int),
                                    c.POINTER(c.c_ulong), c.POINTER(c.c_ulong), c.POINTER(c.c_void_p)]
    x.XFree.argtypes = [c.c_void_p]
    x.XCloseDisplay.argtypes = [c.c_void_p]
    display = x.XOpenDisplay(None)
    assert display
    try:
        window, revert = c.c_ulong(), c.c_int()
        x.XGetInputFocus(display, c.byref(window), c.byref(revert))
        if window.value <= 1: return ""
        prop = x.XInternAtom(display, b"_NET_WM_NAME", False)
        kind, count, remaining, fmt, data = c.c_ulong(), c.c_ulong(), c.c_ulong(), c.c_int(), c.c_void_p()
        x.XGetWindowProperty(display, window, prop, 0, 4096, False, 0, c.byref(kind),
                             c.byref(fmt), c.byref(count), c.byref(remaining), c.byref(data))
        if not data: return ""
        try:
            return c.string_at(data, count.value).decode("utf-8")
        finally:
            x.XFree(data)
    finally:
        x.XCloseDisplay(display)


with tempfile.TemporaryDirectory(prefix="b3ed-async-read-") as temporary:
    root = Path(temporary)
    source, target = root / "source.txt", root / "target.txt"
    source.write_text("base")
    target.write_text("target")
    config = root / "config/b3ed"
    config.mkdir(parents=True)
    (config / "settings.json").write_text(json.dumps({"hot_exit": False, "plugins": False,
        "lsp": False, "git": False, "file_dialogs": "builtin", "caret_blink": False,
        "auto_complete": False, "auto_save": "off"}))
    (config / "keybindings.json").write_text(json.dumps([
        {"keys": ["f10"], "command": "app.revert_file"}]))
    shim = root / "read_gate.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-pthread", str(here / "read_gate.c"), "-ldl", "-o", str(shim)], check=True)
    linked = subprocess.check_output(["ldd", str(binary)], text=True)
    asan = re.search(r"libasan\S* => (\S+)", linked)
    preload = [asan.group(1)] if asan else []
    preload.append(str(shim))
    control = root / "read"
    held, entered, failed = [Path(str(control) + suffix) for suffix in (".hold", ".entered", ".fail")]
    environment = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"),
        XDG_STATE_HOME=str(root / "state"), XDG_DATA_HOME=str(root / "data"),
        LD_PRELOAD=":".join(preload), B3ED_E2E_READ_TARGET=str(target),
        B3ED_E2E_READ_CONTROL=str(control), B3ED_LOG="debug")
    def arm():
        entered.unlink(missing_ok=True)
        failed.unlink(missing_ok=True)
        held.touch()
    def release(): held.unlink(missing_ok=True)
    def open_target(): keys("ctrl+o", "ctrl+a", "text:" + str(target), "Return")
    with (root / "startup.log").open("w") as log:
        startup = subprocess.run([str(binary), "--no-session", str(source), str(target),
            "--exec", "editor.cursor_document_end", "--exec", "type:!", "--exec", "app.save",
            "--screenshot", str(root / "startup.png")], env=environment, stdout=log, stderr=subprocess.STDOUT, timeout=12)
    assert startup.returncode == 0, (root / "startup.log").read_text()
    assert target.read_text() == "target!" and source.read_text() == "base"
    print("ok   async_read_startup_order_exec_and_screenshot", flush=True)
    target.write_text("target")
    with (root / "editor.log").open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(source)], env=environment,
            stdout=log, stderr=subprocess.STDOUT)
        try:
            until(lambda: source.name in title())
            arm()
            open_target()
            until(entered.exists)
            keys("ctrl+End", "text:A")
            until(lambda: "●" in title())
            release()
            time.sleep(.2)
            assert source.name in title()
            keys("ctrl+s")
            until(lambda: source.read_text() == "baseA")
            print("ok   async_read_ui_and_new_edits_cancel_late_open", flush=True)
            arm()
            open_target()
            until(entered.exists)
            keys("Escape", "ctrl+n")
            until(lambda: "untitled" in title())
            release()
            time.sleep(.2)
            assert "untitled" in title()
            keys("ctrl+w")
            until(lambda: source.name in title())
            print("ok   async_read_escape_and_new_tab_keep_focus", flush=True)
            open_target()
            until(lambda: target.name in title())
            keys("ctrl+End", "text:local")
            arm()
            keys("F10")
            until(entered.exists)
            keys("text:new")
            release()
            time.sleep(.2)
            assert "●" in title()
            keys("ctrl+s")
            until(lambda: target.read_text() == "targetlocalnew")
            print("ok   async_read_revert_preserves_edits_made_while_reading", flush=True)
            keys("text:discard")
            arm()
            keys("F10")
            until(entered.exists)
            release()
            until(lambda: "●" not in title())
            keys("ctrl+z", "ctrl+s")
            until(lambda: target.read_text() == "targetlocalnewdiscard")
            print("ok   async_read_revert_remains_one_undo_step", flush=True)
            arm()
            target.write_text("external")
            until(entered.exists)
            keys("ctrl+End", "text:kept")
            release()
            time.sleep(.2)
            keys("ctrl+s")
            until(lambda: target.read_text() == "targetlocalnewdiscardkept")
            print("ok   async_read_external_reload_preserves_new_input", flush=True)
            arm()
            target.write_text("fresh")
            until(entered.exists)
            release()
            time.sleep(.2)
            until(lambda: "●" not in title())
            keys("ctrl+z", "ctrl+s")
            until(lambda: target.read_text() == "targetlocalnewdiscardkept")
            print("ok   async_read_external_reload_is_undoable", flush=True)
            arm()
            keys("text:error", "F10")
            until(entered.exists)
            failed.touch()
            release()
            time.sleep(.2)
            assert "●" in title()
            failed.unlink()
            keys("ctrl+s")
            until(lambda: target.read_text().endswith("error"))
            print("ok   async_read_error_keeps_document", flush=True)
            arm()
            keys("F10")
            until(entered.exists)
            keys("ctrl+w")
            until(lambda: source.name in title())
            release()
            time.sleep(.2)
            assert source.name in title()
            keys("ctrl+q")
            editor.wait(timeout=8)
            assert editor.returncode == 0
            print("ok   async_read_close_cancels_without_reopening", flush=True)
        except BaseException:
            log.flush()
            print((root / "editor.log").read_text(), file=sys.stderr)
            print("Title:", title(), file=sys.stderr)
            raise
        finally:
            release()
            if editor.poll() is None:
                editor.terminate()
                editor.wait(timeout=8)
    diagnostics = (root / "editor.log").read_text()
    assert "Sanitizer" not in diagnostics and "runtime error:" not in diagnostics, diagnostics
