#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Задержанная запись: живой UI, новые правки, Save As, отмена, конфликты и закрытие."""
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
    print("skip async_save: the controlled fsync shim requires Linux")
    raise SystemExit(0)
if not os.environ.get("B3ED_E2E_IN_XVFB"):
    os.environ["B3ED_E2E_IN_XVFB"] = "1"
    os.execvp("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1600x1000x24",
                          sys.executable, __file__, *sys.argv[1:]])
os.environ.pop("WAYLAND_DISPLAY", None)
os.environ["SDL_VIDEO_DRIVER"] = "x11"
binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/debug/src/app/b3ed").resolve()
native_tools = '"syntax_highlighting"' in subprocess.check_output(
    [str(binary), "--print-default-settings"], text=True)


def keys(*steps):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)


def until(predicate, message="Async save did not reach the expected state"):
    deadline = time.monotonic() + 5
    while not predicate():
        assert time.monotonic() < deadline, message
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


with tempfile.TemporaryDirectory(prefix="b3ed-async-save-") as temporary:
    root = Path(temporary)
    project = root / "project"
    project.mkdir()
    source = project / "source.txt"
    source.write_text("base")
    config = root / "config/b3ed"
    config.mkdir(parents=True)
    settings = {"hot_exit": False, "lsp": False, "git": False, "plugins": False,
                "caret_blink": False, "file_dialogs": "builtin", "auto_complete": False,
                "auto_save": "off", "auto_save_delay": 100}
    path = config / "settings.json"
    path.write_text(json.dumps(settings))
    (config / "keybindings.json").write_text(json.dumps([
        {"keys": ["f5"], "command": "app.reload_config"},
        {"keys": ["f7"], "command": "app.save_all"},
        {"keys": ["f8"], "command": "app.close_all"},
        {"keys": ["f10"], "command": "app.revert_file"}]))
    shim = root / "save_gate.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-pthread", str(here / "save_gate.c"), "-ldl", "-o", str(shim)], check=True)
    linked = subprocess.check_output(["ldd", str(binary)], text=True)
    asan = re.search(r"libasan\S* => (\S+)", linked)
    preload = [asan.group(1)] if asan else []
    preload.append(str(shim))
    control = root / "write"
    held, entered, failed = [Path(str(control) + suffix) for suffix in (".hold", ".entered", ".fail")]
    pub_held, pub_entered, pub_failed = [Path(str(control) + ".published" + suffix)
                                       for suffix in (".hold", ".entered", ".fail")]
    environment = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"),
                       XDG_STATE_HOME=str(root / "state"), XDG_DATA_HOME=str(root / "data"),
                       LD_PRELOAD=":".join(preload), B3ED_E2E_SAVE_ROOT=str(project) + "/",
                       B3ED_E2E_SAVE_CONTROL=str(control), B3ED_LOG="debug")

    def arm():
        entered.unlink(missing_ok=True)
        failed.unlink(missing_ok=True)
        held.touch()

    def release():
        held.unlink(missing_ok=True)

    def log_errors(code):
        return (root / "editor.log").read_text().count(f"error={code}")

    def mode(value):
        settings["auto_save"] = value
        path.write_text(json.dumps(settings))
        keys("F5")

    def open_file(target):
        keys("ctrl+o", "ctrl+a", "text:" + str(target), "Return")
        until(lambda: target.name in title())

    with (root / "editor.log").open("w") as log:
        arguments = [str(project), str(source)] if native_tools else [str(source)]
        editor = subprocess.Popen([str(binary), "--no-session", *arguments], env=environment,
                                  stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            until(lambda: source.name in title())
            keys("ctrl+End", "text:A")
            arm()
            keys("ctrl+s")
            until(entered.exists)
            keys("ctrl+n")
            until(lambda: "untitled" in title())  # UI обязан работать при остановленном fsync.
            keys("ctrl+w")
            until(lambda: source.name in title())
            keys("text:B", "ctrl+s", "text:later")
            release()
            expected = "baseAB"
            until(lambda: source.read_text() == expected)
            time.sleep(.2)
            assert source.read_text() == expected and "●" in title()
            keys("ctrl+s")
            expected += "later"
            until(lambda: source.read_text() == expected and "●" not in title())
            print("ok   async_save_ui_and_repeated_save", flush=True)

            arm()
            keys("text:C", "ctrl+s")
            until(entered.exists)
            keys("text:D", "ctrl+w")
            release()
            until(lambda: source.read_text() == expected + "C")
            keys("Escape", "ctrl+End")
            time.sleep(.2)
            assert "●" in title(), "New edits were incorrectly marked saved"
            assert source.name in title(), "Pending close discarded newer edits"
            keys("ctrl+s")
            expected += "CD"
            until(lambda: source.read_text() == expected and "●" not in title())
            print("ok   async_save_new_edits_stay_modified", flush=True)

            def tree_image():
                return subprocess.check_output([sys.executable, str(here / "xpixels.py"),
                                                "hash", "0", "44", "240", "160"], text=True).strip()

            mode("after_delay")
            expected_tree = tree_image() if native_tools else None
            arm()
            keys("text:E")
            until(entered.exists)
            assert list(project.glob(".source.txt.b3ed-*")), "The temporary file must exist during this check"
            if native_tools:
                # Настоящий файл заставляет дерево обновиться, пока автосохранение удерживает временный.
                neighbor = project / "neighbor.txt"
                neighbor.touch()
                until(lambda: tree_image() != expected_tree, "A new file did not appear in the project tree")
                neighbor.unlink()
                until(lambda: tree_image() == expected_tree, "Auto Save moved the project tree rows")
                print("ok   async_save_temp_file_keeps_tree_stable", flush=True)
            source.write_text("foreign")
            release()
            time.sleep(.3)
            assert source.read_text() == "foreign"
            assert "●" in title()
            keys("ctrl+s")
            expected += "E"
            until(lambda: source.read_text() == expected and "●" not in title())
            mode("off")
            print("ok   async_save_external_conflict_and_explicit_retry", flush=True)

            arm()
            keys("text:F", "ctrl+s")
            until(entered.exists)
            failed.touch()
            release()
            time.sleep(.3)
            assert source.read_text() == expected
            assert "●" in title()
            failed.unlink()
            keys("ctrl+s")
            expected += "F"
            until(lambda: source.read_text() == expected and "●" not in title())
            print("ok   async_save_error_keeps_changes_and_retry_recovers", flush=True)

            before_conflicts = log_errors(-7)
            pub_held.touch()
            keys("text:pubA", "ctrl+s")
            until(pub_entered.exists)
            keys("text:pubB", "ctrl+s")
            source.write_text("foreign after publication")
            pub_held.unlink()
            until(lambda: log_errors(-7) > before_conflicts)
            assert source.read_text() == "foreign after publication"
            keys("ctrl+s")
            expected += "pubApubB"
            until(lambda: source.read_text() == expected and "●" not in title())
            print("ok   async_save_external_change_after_publication_is_not_adopted", flush=True)

            pub_entered.unlink()
            before_errors = log_errors(28)
            pub_held.touch()
            keys("text:dir-error", "ctrl+s")
            until(pub_entered.exists)
            pub_failed.touch()
            pub_held.unlink()
            until(lambda: log_errors(28) > before_errors)
            expected += "dir-error"
            assert source.read_text() == expected and "●" in title()
            pub_failed.unlink()
            keys("ctrl+s")
            until(lambda: source.read_text() == expected and "●" not in title())
            print("ok   async_save_published_directory_error_keeps_modified_state", flush=True)

            mode("on_focus_change")
            arm()
            keys("text:focusA", "ctrl+s")
            until(entered.exists)
            keys("text:focusB", "ctrl+s", "text:focusC", "ctrl+n")
            until(lambda: "untitled" in title())
            keys("ctrl+w", "text:focusD")
            release()
            expected += "focusAfocusBfocusC"
            until(lambda: source.read_text() == expected)
            time.sleep(.2)
            assert "●" in title()
            keys("ctrl+s")
            expected += "focusD"
            until(lambda: source.read_text() == expected and "●" not in title())
            mode("off")
            print("ok   async_save_manual_priority_and_focus_snapshots", flush=True)

            mode("after_delay")
            arm()
            keys("text:cancelled-auto")
            until(entered.exists)
            mode("off")
            release()
            time.sleep(.3)
            assert source.read_text() == expected
            mode("after_delay")
            expected += "cancelled-auto"
            until(lambda: source.read_text() == expected and "●" not in title())
            mode("off")
            print("ok   async_save_disabling_and_reenabling_auto_save", flush=True)

            mode("after_delay")
            arm()
            keys("text:auto-before-manual")
            until(entered.exists)
            keys("text:manual", "ctrl+s")
            mode("off")
            release()
            expected += "auto-before-manualmanual"
            until(lambda: source.read_text() == expected and "●" not in title())
            print("ok   async_save_disabling_auto_preserves_queued_manual_save", flush=True)

            arm()
            keys("text:reverted", "ctrl+s")
            until(entered.exists)
            keys("F10")
            release()
            until(lambda: "●" not in title())
            assert source.read_text() == expected
            keys("ctrl+z", "ctrl+s")
            expected += "reverted"
            until(lambda: source.read_text() == expected and "●" not in title())
            print("ok   async_save_revert_cancels_and_remains_undoable", flush=True)

            old_source = source
            source = project / "renamed.txt"
            arm()
            keys("ctrl+shift+s", "ctrl+a", "text:" + str(source), "Return")
            until(entered.exists)
            keys("text:G", "ctrl+s")
            release()
            until(lambda: source.exists() and source.read_text() == expected + "G" and source.name in title() and "●" not in title())
            assert old_source.read_text() == expected
            expected += "G"
            print("ok   async_save_save_as_and_followup_keep_the_new_path", flush=True)

            arm()
            keys("text:H", "ctrl+s")
            until(entered.exists)
            second = project / "second.txt"
            second.write_text("second")
            open_file(second)
            keys("ctrl+End", "text:2", "F7", "F8", "ctrl+n")
            until(lambda: "untitled" in title())
            release()
            expected += "H"
            until(lambda: source.read_text() == expected and second.read_text() == "second2")
            keys("ctrl+w")
            until(lambda: source.name not in title() and second.name not in title() and "untitled" not in title())
            open_file(source)
            print("ok   async_save_save_all_and_close_all_preserve_new_tabs", flush=True)

            arm()
            keys("ctrl+End", "text:I", "ctrl+s")
            until(entered.exists)
            keys("ctrl+w")
            assert source.name in title()
            release()
            expected += "I"
            until(lambda: source.read_text() == expected and source.name not in title())
            open_file(source)
            print("ok   async_save_close_waits_for_publication", flush=True)

            arm()
            keys("ctrl+End", "text:J", "ctrl+s")
            until(entered.exists)
            keys("ctrl+q")
            assert editor.poll() is None
            release()
            editor.wait(timeout=8)
            assert editor.returncode == 0
            assert source.read_text() == expected + "J"
            print("ok   async_save_quit_waits_for_publication", flush=True)
        except BaseException:
            log.flush()
            print((root / "editor.log").read_text(), file=sys.stderr)
            print("Title:", title(), file=sys.stderr)
            raise
        finally:
            release()
            pub_held.unlink(missing_ok=True)
            if editor.poll() is None:
                editor.terminate()
                editor.wait(timeout=8)
    diagnostics = (root / "editor.log").read_text()
    assert "Sanitizer" not in diagnostics and "runtime error:" not in diagnostics, diagnostics
