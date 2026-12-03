#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Эмуляция клавиатуры в X11 через расширение XTEST (как xdotool, без зависимостей).

Аргументы — шаги сценария:
  text:<строка>   набрать текст (Shift нажимается автоматически, где нужен)
  <сочетание>     нажать сочетание: ctrl+s, ctrl+alt+Down, shift+Tab, Return, F5
  sleep:<сек>     пауза
  move:x,y       переместить указатель относительно окна с фокусом
  click:x,y,button щёлкнуть кнопкой 1 (левой), 2 (средней) или 3 (правой)
  drag:x1,y1,x2,y2  протянуть левой кнопкой мыши из (x1, y1) в (x2, y2) — пиксели
                  относительно окна с фокусом ввода (окна редактора)

Нужны только libX11 и libXtst (есть в любой X11-системе, в т.ч. Xvfb и WSLg).
"""
import atexit
import ctypes
import signal
import sys
import time

x11 = ctypes.CDLL("libX11.so.6")
xtst = ctypes.CDLL("libXtst.so.6")
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
x11.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
x11.XKeysymToKeycode.restype = ctypes.c_ubyte
x11.XStringToKeysym.argtypes = [ctypes.c_char_p]
x11.XStringToKeysym.restype = ctypes.c_ulong
x11.XkbKeycodeToKeysym.argtypes = [ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_int, ctypes.c_int]
x11.XkbKeycodeToKeysym.restype = ctypes.c_ulong
x11.XFlush.argtypes = [ctypes.c_void_p]
x11.XAutoRepeatOff.argtypes = [ctypes.c_void_p]
x11.XAutoRepeatOn.argtypes = [ctypes.c_void_p]
xtst.XTestFakeKeyEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
xtst.XTestQueryExtension.argtypes = [ctypes.c_void_p] + [ctypes.POINTER(ctypes.c_int)] * 4
xtst.XTestFakeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
xtst.XTestFakeButtonEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
x11.XDefaultRootWindow.restype = ctypes.c_ulong
x11.XGetInputFocus.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_int)]
x11.XTranslateCoordinates.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_int, ctypes.c_int,
                                      ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
                                      ctypes.POINTER(ctypes.c_ulong)]

MODIFIERS = {"ctrl": "Control_L", "shift": "Shift_L", "alt": "Alt_L", "super": "Super_L"}
STEP_DELAY = 0.02

display = x11.XOpenDisplay(None)
if not display:
    sys.exit("xkeys: cannot open X display")
_i = [ctypes.c_int() for _ in range(4)]
if not xtst.XTestQueryExtension(display, *[ctypes.byref(v) for v in _i]):
    sys.exit("xkeys: XTEST extension is not available")

# Автоповтор X-сервера выключаем на время сценария: если сервер подвиснет под нагрузкой
# между нажатием и отпусканием, он сгенерирует повторы, и тест станет нестабильным.
# Это глобальная настройка сервера — обязательно восстанавливаем при любом выходе.
def _restore_autorepeat() -> None:
    x11.XAutoRepeatOn(display)
    x11.XFlush(display)


x11.XAutoRepeatOff(display)
x11.XFlush(display)
atexit.register(_restore_autorepeat)
for _sig in (signal.SIGINT, signal.SIGTERM):
    signal.signal(_sig, lambda *_: sys.exit(1))


def keycode(keysym: int) -> int:
    kc = x11.XKeysymToKeycode(display, keysym)
    if not kc:
        sys.exit(f"xkeys: no key for keysym 0x{keysym:x}")
    return kc


def send(kc: int, down: bool) -> None:
    xtst.XTestFakeKeyEvent(display, kc, 1 if down else 0, 0)
    x11.XFlush(display)
    time.sleep(STEP_DELAY)


def named_keysym(name: str) -> int:
    ks = x11.XStringToKeysym(name.encode())
    if not ks and len(name) == 1:
        ks = ord(name)  # для Latin-1 keysym совпадает с кодовой точкой
    if not ks:
        sys.exit(f"xkeys: unknown key '{name}'")
    return ks


def tap(combo: str) -> None:
    parts = combo.split("+")
    mods = [keycode(named_keysym(MODIFIERS[m])) for m in parts[:-1]]
    kc = keycode(named_keysym(parts[-1]))
    for m in mods:
        send(m, True)
    send(kc, True)
    send(kc, False)
    for m in reversed(mods):
        send(m, False)


def type_char(ch: str) -> None:
    ks = {"\n": 0xFF0D, "\t": 0xFF09}.get(ch, ord(ch))
    if ks > 0xFF and ks < 0xFF00:
        sys.exit(f"xkeys: only Latin-1 text is supported, got {ch!r}")
    kc = keycode(ks)
    # Символ на втором уровне клавиши (заглавная буква, '!', ...) — нужен Shift.
    shifted = x11.XkbKeycodeToKeysym(display, kc, 0, 0) != ks
    shift = keycode(named_keysym("Shift_L"))
    if shifted:
        send(shift, True)
    send(kc, True)
    send(kc, False)
    if shifted:
        send(shift, False)


def window_origin() -> tuple[int, int]:
    """Положение окна с фокусом ввода на экране (левый верхний угол клиентской области)."""
    win = ctypes.c_ulong()
    revert = ctypes.c_int()
    x11.XGetInputFocus(display, ctypes.byref(win), ctypes.byref(revert))
    if win.value <= 1:  # None / PointerRoot
        sys.exit("xkeys: no window has the input focus")
    x, y = ctypes.c_int(), ctypes.c_int()
    child = ctypes.c_ulong()
    x11.XTranslateCoordinates(display, win.value, x11.XDefaultRootWindow(display), 0, 0,
                              ctypes.byref(x), ctypes.byref(y), ctypes.byref(child))
    return x.value, y.value


def move(x: int, y: int) -> None:
    xtst.XTestFakeMotionEvent(display, -1, x, y, 0)
    x11.XFlush(display)
    time.sleep(STEP_DELAY)


def drag(x1: int, y1: int, x2: int, y2: int) -> None:
    ox, oy = window_origin()
    move(ox + x1, oy + y1)
    xtst.XTestFakeButtonEvent(display, 1, 1, 0)
    x11.XFlush(display)
    steps = 10  # промежуточные точки: как настоящая рука, а не прыжок
    for i in range(1, steps + 1):
        move(ox + x1 + (x2 - x1) * i // steps, oy + y1 + (y2 - y1) * i // steps)
    xtst.XTestFakeButtonEvent(display, 1, 0, 0)
    x11.XFlush(display)
    time.sleep(STEP_DELAY)


for step in sys.argv[1:]:
    if step.startswith("sleep:"):
        time.sleep(float(step[6:]))
    elif step.startswith("drag:"):
        drag(*(int(v) for v in step[5:].split(",")))
    elif step.startswith("move:"):
        x, y = (int(value) for value in step[5:].split(","))
        ox, oy = window_origin()
        move(ox + x, oy + y)
    elif step.startswith("click:"):
        x, y, button = (int(value) for value in step[6:].split(","))
        if button not in (1, 2, 3):
            sys.exit("xkeys: button must be 1, 2 or 3")
        ox, oy = window_origin()
        move(ox + x, oy + y)
        xtst.XTestFakeButtonEvent(display, button, 1, 0)
        xtst.XTestFakeButtonEvent(display, button, 0, 0)
        x11.XFlush(display)
        time.sleep(STEP_DELAY)
    elif step.startswith("text:"):
        for c in step[5:]:
            type_char(c)
    else:
        tap(step)
