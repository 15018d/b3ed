#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Настоящие пиксели меню: отсутствующие в основном шрифте буквы не становятся tofu."""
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


def menu_glyphs():
    x = c.CDLL("libX11.so.6")
    x.XOpenDisplay.restype = c.c_void_p
    x.XGetInputFocus.argtypes = [c.c_void_p, c.POINTER(c.c_ulong), c.POINTER(c.c_int)]
    x.XGetImage.argtypes = [c.c_void_p, c.c_ulong, c.c_int, c.c_int, c.c_uint, c.c_uint, c.c_ulong, c.c_int]
    x.XGetImage.restype = c.c_void_p
    x.XGetPixel.argtypes = [c.c_void_p, c.c_int, c.c_int]
    x.XGetPixel.restype = c.c_ulong
    x.XDestroyImage.argtypes = [c.c_void_p]
    x.XCloseDisplay.argtypes = [c.c_void_p]
    display = x.XOpenDisplay(None)
    assert display, "Cannot open X11 display"
    window, revert = c.c_ulong(), c.c_int()
    x.XGetInputFocus(display, c.byref(window), c.byref(revert))
    assert window.value > 1, "Editor does not have focus"
    # У закреплённого Font Awesome при 24 px высота полосы — 48 px, а первый
    # обычный заголовок после двух проверочных букв начинается правее 100 px.
    image = x.XGetImage(display, window, 0, 0, 100, 44, 0xFFFFFFFF, 2)
    assert image, "Cannot capture menu bar"
    try:
        columns = []
        for col in range(100):
            pixels = {row for row in range(44) if x.XGetPixel(image, col, row) & 0xFFFFFF != 0x2B2D30}
            if pixels:
                columns.append((col, pixels))
    finally:
        x.XDestroyImage(image)
        x.XCloseDisplay(display)
    groups = []
    for col, pixels in columns:
        if not groups or col != groups[-1][-1][0] + 1:
            groups.append([])
        groups[-1].append((col, pixels))
    assert len(groups) == 2, f"Expected two menu glyphs, got {len(groups)}"
    masks = []
    for group in groups:
        left, top = group[0][0], min(min(pixels) for _, pixels in group)
        masks.append({(col - left, row - top) for col, pixels in group for row in pixels})
    return masks


with tempfile.TemporaryDirectory(prefix="b3ed-font-fallback-") as temporary:
    root = Path(temporary)
    config = root / "config/b3ed"
    config.mkdir(parents=True)
    font = here.parent.parent / "resources/fonts/fontawesome-free-6.7.2-solid.ttf"
    # В этом неизменённом встроенном шрифте нет кириллицы. Ж и Ш должны прийти
    # из системного запасного шрифта; прямой рендер основным даёт одинаковые квадраты.
    (config / "settings.json").write_text(json.dumps({
        "ui_font_face": str(font.resolve()), "font_size": 24, "color_theme": "dark",
        "hot_exit": False, "plugins": False, "git": False, "lsp": False, "caret_blink": False}))
    (config / "menu.json").write_text(json.dumps([
        {"id": "file", "caption": "Ж", "children": []},
        {"id": "edit", "caption": "Ш", "children": []}], ensure_ascii=False))
    document = root / "sample.txt"
    document.write_text("Ж Ш\n")
    environment = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"),
                       XDG_STATE_HOME=str(root / "state"), XDG_DATA_HOME=str(root / "data"))
    log_path = root / "editor.log"
    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(document)], env=environment,
                                  stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            first, second = menu_glyphs()
            assert first != second, "Distinct menu letters rendered as identical missing-glyph boxes"
            subprocess.run([sys.executable, str(here / "xkeys.py"), "ctrl+q"], check=True)
            assert editor.wait(timeout=8) == 0
            print("ok   font_fallback_menu_uses_distinct_system_glyphs", flush=True)
        except BaseException:
            log.flush()
            print(log_path.read_text(), file=sys.stderr)
            raise
        finally:
            if editor.poll() is None:
                editor.terminate()
                editor.wait(timeout=8)
    diagnostics = log_path.read_text()
    assert "Sanitizer" not in diagnostics and "runtime error:" not in diagnostics, diagnostics
    assert document.read_text() == "Ж Ш\n"
