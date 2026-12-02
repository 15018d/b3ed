#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Проверка настоящих пикселей окна с фокусом через X11, без Pillow/ImageMagick.

pixel x y RRGGBB — точный цвет; count x y w h RRGGBB минимум — число пикселей.
absent x y w h RRGGBB — цвет отсутствует. hash x y w h — отпечаток области.
Координаты относительно клиентской области окна, как в xkeys.py.
"""
import ctypes as c
from array import array
import hashlib
import sys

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
if not display:
    sys.exit("xpixels: cannot open display")
window, revert = c.c_ulong(), c.c_int()
x.XGetInputFocus(display, c.byref(window), c.byref(revert))
if window.value <= 1:
    sys.exit("xpixels: no window has input focus")
mode = sys.argv[1]
left, top = map(int, sys.argv[2:4])
width, height = (1, 1) if mode == "pixel" else map(int, sys.argv[4:6])
image = x.XGetImage(display, window.value, left, top, width, height, 0xFFFFFFFF, 2)
if not image:
    sys.exit("xpixels: cannot read window image")
try:
    if mode == "hash":
        pixels = array("I", (x.XGetPixel(image, col, row) & 0xFFFFFF
                             for row in range(height) for col in range(width)))
        print(hashlib.sha256(pixels.tobytes()).hexdigest())
    elif mode == "pixel":
        expected = int(sys.argv[4], 16)
        actual = x.XGetPixel(image, 0, 0) & 0xFFFFFF
        assert actual == expected, f"Pixel ({left},{top}): #{actual:06X}, expected #{expected:06X}"
    else:
        expected = int(sys.argv[6], 16)
        count = sum((x.XGetPixel(image, col, row) & 0xFFFFFF) == expected
                    for row in range(height) for col in range(width))
        if mode == "absent":
            assert count == 0, f"Color #{expected:06X}: unexpected {count} pixels"
        else:
            minimum = int(sys.argv[7])
            assert count >= minimum, f"Color #{expected:06X}: {count} pixels, expected at least {minimum}"
finally:
    x.XDestroyImage(image)
    x.XCloseDisplay(display)
