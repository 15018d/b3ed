#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Фоновое восстановление сессии: живой UI, новые правки и защита резервных копий."""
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
    print("skip session_restore: the controlled read shim requires Linux")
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


def until(predicate):
    deadline = time.monotonic() + 5
    while not predicate():
        assert time.monotonic() < deadline, "Session recovery did not reach the expected state"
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


def run_case(name, action, target_backup=False, corrupt=False):
    with tempfile.TemporaryDirectory(prefix="b3ed-session-restore-") as temporary:
        root = Path(temporary)
        source = root / "source.txt"
        source.write_text("disk")
        config = root / "config/b3ed"
        config.mkdir(parents=True)
        (config / "settings.json").write_text(json.dumps({"hot_exit": True, "plugins": False,
            "git": False, "lsp": False, "auto_save": "off", "auto_complete": False,
            "file_dialogs": "builtin", "caret_blink": False}))
        state = root / "state/b3ed/sessions/no-folder"
        backups = state / "buffers"
        backups.mkdir(parents=True)
        (backups / "recover0.txt").write_text("restored")
        (backups / "recover1.txt").write_text("draft")
        saved = {"version": 1, "buffers": [
            {"path": str(source), "unsaved": {"key": "recover0", "encoding": "UTF-8", "line_ending": "LF"}},
            {"unsaved": {"key": "recover1", "encoding": "UTF-8", "line_ending": "LF"}}],
            "groups": [{"views": [{"buffer": 0, "selections": [[8,8]]}, {"buffer": 1, "selections": [[5,5]]}], "active": 1},
                       {"views": [{"buffer": 0, "selections": [[8,8]]}], "active": 0}],
            "layout": {"row": True, "weights": [.4,.6], "children": [{},{}]}, "active_group": 1}
        canonical = state / "session.json"
        canonical.write_text(json.dumps(saved))
        if corrupt: canonical.write_text("{broken")
        original = canonical.read_bytes()
        shim = root / "read_gate.so"
        subprocess.run(["cc", "-shared", "-fPIC", "-pthread", str(here / "read_gate.c"), "-ldl", "-o", str(shim)], check=True)
        linked = subprocess.check_output(["ldd", str(binary)], text=True)
        asan = re.search(r"libasan\S* => (\S+)", linked)
        preload = [asan.group(1)] if asan else []
        preload.append(str(shim))
        control = root / "read"
        held, entered = [Path(str(control) + suffix) for suffix in (".hold", ".entered")]
        held.touch()
        env = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"), XDG_STATE_HOME=str(root / "state"),
            XDG_DATA_HOME=str(root / "data"), LD_PRELOAD=":".join(preload), B3ED_LOG="debug",
            B3ED_E2E_READ_TARGET=str(canonical if target_backup == "metadata" else backups / "recover0.txt" if target_backup else source),
            B3ED_E2E_READ_CONTROL=str(control))
        def release(): held.unlink(missing_ok=True)
        def restored(): return "session restored:" in (root / "editor.log").read_text()
        with (root / "editor.log").open("w") as log:
            editor = subprocess.Popen([str(binary)], env=env, stdout=log, stderr=subprocess.STDOUT)
            try:
                until(entered.exists)
                action(root, source, canonical, original, release, restored, editor)
                if editor.poll() is None:
                    keys("ctrl+q")
                    editor.wait(timeout=8)
                assert editor.returncode == 0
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
        print("ok   " + name, flush=True)

def wait_window(): until(lambda: "b3ed" in title().lower())
def save_as(path): keys("ctrl+s", "ctrl+a", "text:" + str(path), "Return")
def open_file(path): keys("ctrl+o", "ctrl+a", "text:" + str(path), "Return")

def plain(root, source, canonical, original, release, restored, editor):
    wait_window()
    release()
    until(lambda: restored() and source.name in title())
    keys("text:!", "ctrl+s")
    until(lambda: source.read_text() == "restored!")
    keys("ctrl+1")
    until(lambda: "untitled" in title())
    draft = root / "draft.txt"
    save_as(draft)
    until(lambda: draft.exists() and draft.read_text() == "draft")
    keys("ctrl+2")
    until(lambda: source.name in title())

run_case("session_async_restore_splits_selection_and_draft", plain)

def editing(root, source, canonical, original, release, restored, editor):
    wait_window()
    keys("ctrl+n", "text:live")
    until(lambda: "untitled" in title())
    time.sleep(.7)
    assert canonical.read_bytes() == original, "Partial UI overwrote the recovery session"
    release()
    until(restored)
    assert "untitled" in title()
    keys("text:X")
    live = root / "live.txt"
    save_as(live)
    until(lambda: live.exists() and live.read_text() == "liveX")
    keys("alt+2", "ctrl+s")
    until(lambda: source.read_text() == "restored")
    assert (canonical.parent / "buffers").exists()

run_case("session_async_live_edit_and_no_early_write", editing)

def collision(root, source, canonical, original, release, restored, editor):
    wait_window()
    open_file(source)
    until(lambda: source.name in title())
    keys("ctrl+End", "text:new")
    release()
    until(restored)
    assert source.name in title() and "Recovered" not in title()
    keys("ctrl+s")
    until(lambda: source.read_text() == "disknew")
    keys("alt+2")
    until(lambda: "Recovered" in title())
    keys("ctrl+z")
    until(lambda: "●" in title())
    keys("ctrl+shift+z")
    recovered = root / "recovered.txt"
    save_as(recovered)
    until(lambda: recovered.exists() and recovered.read_text() == "restored")
    assert source.read_text() == "disknew"

run_case("session_async_collision_keeps_both_versions", collision, target_backup=True)

def close_source(root, source, canonical, original, release, restored, editor):
    wait_window()
    open_file(source)
    until(lambda: source.name in title())
    keys("ctrl+w", "ctrl+n", "text:current")
    release()
    until(restored)
    assert "untitled" in title()
    keys("alt+2")
    until(lambda: "Recovered" in title())
    recovered = root / "closed-recovery.txt"
    save_as(recovered)
    until(lambda: recovered.exists() and recovered.read_text() == "restored")
    assert source.read_text() == "disk"

run_case("session_async_closed_path_recovers_to_separate_tab", close_source, target_backup=True)

def quit_wait(root, source, canonical, original, release, restored, editor):
    wait_window()
    keys("ctrl+q")
    time.sleep(.2)
    assert editor.poll() is None and canonical.read_bytes() == original
    release()
    editor.wait(timeout=8)
    snapshot = json.loads(canonical.read_text())
    recovered = []
    for buffer in snapshot["buffers"]:
        if "unsaved" in buffer:
            recovered.append((canonical.parent / "buffers" / (buffer["unsaved"]["key"] + ".txt")).read_text())
    assert "restored" in recovered and "draft" in recovered

run_case("session_async_quit_waits_and_preserves_unsaved_data", quit_wait)

run_case("session_async_metadata_load_is_background", editing, target_backup="metadata")

def bad_metadata(root, source, canonical, original, release, restored, editor):
    wait_window()
    keys("ctrl+n", "text:new unsaved")
    until(lambda: "untitled" in title())
    release()
    until(lambda: "Session not restored:" in (root / "editor.log").read_text())
    live = root / "after-error.txt"
    save_as(live)
    until(lambda: live.exists() and live.read_text() == "new unsaved")
    time.sleep(.7)
    assert canonical.read_bytes() == original
    assert (canonical.parent / "buffers/recover0.txt").read_text() == "restored"

run_case("session_async_error_preserves_canonical_and_backups", bad_metadata, target_backup="metadata", corrupt=True)

def switch_folder(root, source, canonical, original, release, restored, editor):
    wait_window()
    folder = root / "another-folder"
    folder.mkdir()
    keys("ctrl+k", "ctrl+o", "ctrl+a", "text:" + str(folder) + "/", "Return")
    time.sleep(.2)
    assert canonical.read_bytes() == original
    release()
    until(restored)
    def switched():
        try:
            last = json.loads((root / "state/b3ed/last.json").read_text())
            return str(folder) in json.dumps(last)
        except (OSError, json.JSONDecodeError):
            return False
    until(switched)
    keys("ctrl+q")
    editor.wait(timeout=8)
    snapshot = json.loads(canonical.read_text())
    texts = [(canonical.parent / "buffers" / (b["unsaved"]["key"] + ".txt")).read_text()
             for b in snapshot["buffers"] if "unsaved" in b]
    assert "restored" in texts and "draft" in texts

if native_tools:
    run_case("session_async_folder_switch_waits_for_recovery", switch_folder)
