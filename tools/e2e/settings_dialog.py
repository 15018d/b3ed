#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Окно настроек: категории, проверка ввода, сохранение, меню и изоляция документа."""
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


def until(predicate):
    deadline = time.monotonic() + 5
    while not predicate():
        assert time.monotonic() < deadline, "Settings did not reach the expected state"
        time.sleep(.02)


def resize(width, height, cycle_focus=False):
    x11 = ctypes.CDLL("libX11.so.6")
    x11.XOpenDisplay.restype = ctypes.c_void_p
    x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x11.XGetInputFocus.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_int)]
    x11.XResizeWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_uint, ctypes.c_uint]
    x11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
    x11.XSetInputFocus.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_ulong]
    x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
    display = x11.XOpenDisplay(None)
    assert display
    window, revert = ctypes.c_ulong(), ctypes.c_int()
    x11.XGetInputFocus(display, ctypes.byref(window), ctypes.byref(revert))
    x11.XResizeWindow(display, window, width, height)
    x11.XSync(display, False)
    if cycle_focus:
        x11.XSetInputFocus(display, 0, 0, 0)
        x11.XSync(display, False)
        time.sleep(.2)
        x11.XSetInputFocus(display, window, 2, 0)
        x11.XSync(display, False)
    x11.XCloseDisplay(display)


with tempfile.TemporaryDirectory(prefix="b3ed-settings-dialog-") as temporary:
    root = Path(temporary)
    config = root / "config/b3ed"
    config.mkdir(parents=True)
    path = config / "settings.json"
    path.write_text('// Keep this comment\n' + json.dumps({
        "hot_exit": False, "caret_blink": False, "git": False, "plugins": False,
        "file_dialogs": "builtin", "auto_complete": False}))
    bindings = [{"keys": ["f6"], "command": "app.open_settings", "args": {"category": "menu"}},
                {"keys": ["f7"], "command": "app.open_settings", "args": {"category": "editing"}},
                {"keys": ["f9"], "command": "settings.reset"}]
    (config / "keybindings.json").write_text(json.dumps(bindings))
    (config / "themes").mkdir()
    (config / "themes/local-test.json").write_text('{"base":"dark","name":"Local test"}')
    project = root / "project"
    (project / ".b3ed").mkdir(parents=True)
    project_settings = project / ".b3ed/settings.json"
    project_settings.write_text('{"tab_size":8,"[cpp]":{"tab_size":6}}')
    document = project / "document.cpp"
    document.write_text("original")

    def values():
        text = path.read_text()
        assert text.startswith("// Keep this comment\n")
        return json.loads(text[text.index("{"):])

    environment = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"),
                       XDG_STATE_HOME=str(root / "state"), XDG_DATA_HOME=str(root / "data"))
    with (root / "editor.log").open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(project), str(document)], env=environment,
                                  stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))
            # Сокращённая полоса: Settings — пятый видимый заголовок, хотя его
            # исходный индекс другой. Мышь должна открыть именно его меню.
            keys("drag:224,16,224,16", "Down", "Return", "Down", "Down", "Down", "ctrl+a", "text:18", "Return")
            until(lambda: values().get("font_size") == 18)
            keys("F9", "Escape", "F6")
            before = values()
            keys("drag:1000,220,1000,220")
            until(lambda: values() != before)
            changed = [key for key in values() if values().get(key) != before.get(key)]
            assert len(changed) == 1 and changed[0] in {"menu_selection", "menu_layout", "menu_project", "menu_code"}
            assert values()[changed[0]] is True
            keys("F9", "Escape")
            until(lambda: values()[changed[0]] is False)
            print("ok   settings_dialog_mouse_menu_and_controls", flush=True)
            keys("F7", "Return")
            until(lambda: values().get("word_wrap") is True)
            # Название выбирает строку; Off/On задают состояние, а не инвертируют его.
            before = path.read_text()
            keys("drag:400,150,400,150", "drag:1000,160,1000,160", "drag:1000,160,1000,160")
            assert path.read_text() == before
            keys("drag:800,160,800,160")
            until(lambda: values().get("word_wrap") is False)
            before = path.read_text()
            keys("drag:800,160,800,160")
            assert path.read_text() == before
            keys("space")
            until(lambda: values().get("word_wrap") is True)
            print("ok   settings_dialog_explicit_boolean_choices_and_keyboard", flush=True)
            before = values()
            keys("Tab", "Return", "Down")
            assert values() == before  # Открытие и навигация ничего не сохраняют.
            keys("Return")
            until(lambda: values().get("draw_white_space") == "selection")
            keys("Return", "drag:800,338,800,338")
            until(lambda: values().get("draw_white_space") == "all")
            keys("Return", "text:selection", "Escape")
            assert values()["draw_white_space"] == "all"
            keys("Return", "text:selection", "Return")
            until(lambda: values().get("draw_white_space") == "selection")
            print("ok   settings_dialog_switch_and_choice", flush=True)

            # Длинный диапазон остаётся полем с проверкой, короткий — списком.
            keys("Tab", "Tab", "ctrl+a", "text:-1", "Return", "Tab")
            assert "scroll_margin" not in values()
            keys("ctrl+a", "text:2", "Return")
            until(lambda: values().get("scroll_margin") == 2)
            keys("ctrl+z", "Return")
            assert values()["scroll_margin"] == 2
            keys("ctrl+a", "text:-1", "ctrl+f")
            assert values()["scroll_margin"] == 2
            keys("drag:500,45,500,45", "text:font", "ctrl+a", "text:2", "Return")
            assert values()["scroll_margin"] == 2  # Ошибка не теряет черновик при поиске.
            keys("ctrl+a", "text:3", "Escape")
            assert values()["scroll_margin"] == 2
            print("ok   settings_dialog_validation_undo_and_discard", flush=True)

            keys("F7", "Down", "Down", "Down", "Down", "Down", "Return", "text:16", "Return")
            until(lambda: values().get("tab_size") == 16)
            keys("Return", "text:no-such-width", "Return")
            assert values()["tab_size"] == 16  # Пустой результат не меняет значение.
            keys("Escape", "Return", "text:2", "Return")
            until(lambda: values().get("tab_size") == 2)
            keys("Return", "Down", "Tab", "Return")
            until(lambda: values().get("translate_tabs_to_spaces") is False)
            assert values()["tab_size"] == 2  # Tab отменяет выбор и меняет поле.
            keys("F9", "Escape")
            print("ok   settings_dialog_integer_choices_and_cancel", flush=True)

            keys("F6", "Return")
            until(lambda: values().get("menu_bar") is False)
            keys("Return")
            until(lambda: values().get("menu_bar") is True)
            keys("Down", "Down", "Down", "Down", "Down", "Return")
            until(lambda: values().get("menu_git") is True)
            keys("F9")
            until(lambda: values().get("menu_git") is False)
            keys("Escape", "alt+l", "Escape")
            print("ok   settings_dialog_menu_visibility_and_defaults", flush=True)

            # Поле размера шрифта: смена метрик не должна разрушить фокус/поле.
            keys("ctrl+comma", "Down", "Down", "Down", "ctrl+a", "text:18", "Return")
            until(lambda: values().get("font_size") == 18)
            resize(1200, 800, cycle_focus=True)
            keys("ctrl+a", "text:17", "Return")
            until(lambda: values().get("font_size") == 17)
            keys("F9")
            until(lambda: values().get("font_size") == 15)
            keys("ctrl+a", "text:0", "drag:930,765,930,765", "ctrl+a", "text:17", "Return")
            until(lambda: values().get("font_size") == 17)
            keys("F9")
            until(lambda: values().get("font_size") == 15)
            # Ctrl+Tab меняет категорию, а не вкладку документа.
            keys("ctrl+Tab", "Return")
            until(lambda: values().get("word_wrap") is False)
            keys("Escape", "ctrl+End", "text:!", "ctrl+s")
            until(lambda: document.read_text() == "original!")
            print("ok   settings_dialog_font_category_and_editor_focus", flush=True)

            keys("ctrl+comma", "Return", "text:local-test", "Return")
            until(lambda: values().get("color_theme") == "themes/local-test.json")
            keys("F9", "Return", "text:light", "Return")
            until(lambda: values().get("color_theme") == "light")
            keys("F9", "Down", "Return", "text:none", "Return")
            until(lambda: values().get("icon_theme") == "none")
            keys("F9", "Down", "Return", "text:DejaVu Sans Mono", "Return")
            until(lambda: values().get("font_face") == "DejaVu Sans Mono")
            # Произвольный путь вводится через Custom... и не теряется при открытии списка.
            font_path = subprocess.check_output(["fc-match", "-f", "%{file}", "monospace"], text=True)
            keys("Return", "text:" + font_path, "Return", "Return")
            until(lambda: values().get("font_face") == font_path)
            keys("Return", "Return")
            assert values()["font_face"] == font_path
            keys("F9", "Return", "text:Custom", "Return", "alt+Down", "text:System monospace", "Return")
            until(lambda: values().get("font_face") == "monospace")
            keys("Escape")
            print("ok   settings_dialog_theme_font_catalogs_and_custom_path", flush=True)

            keys("ctrl+comma", "ctrl+f", "text:Interface font family", "Return", "Return",
                 "text:Same as editor", "Return")
            until(lambda: values().get("ui_font_face") == "editor")
            keys("Return", "text:System sans-serif", "Return")
            until(lambda: values().get("ui_font_face") == "sans-serif")
            keys("Escape")
            print("ok   settings_dialog_interface_font_changes_live", flush=True)

            keys("F7", "ctrl+n", "ctrl+f", "text:ignored", "Escape", "Escape", "Escape", "ctrl+End", "text:?", "ctrl+s")
            until(lambda: document.read_text() == "original!?")
            print("ok   settings_dialog_modal_shortcuts_keep_document_safe", flush=True)

            # Поиск из Editor находит Appearance; ввод и Undo принадлежат поиску/значению.
            keys("F7", "ctrl+f", "text:font size", "Return", "ctrl+a", "text:16", "Return")
            until(lambda: values().get("font_size") == 16)
            keys("drag:1020,45,1020,45", "ctrl+a", "text:15", "Page_Down")
            until(lambda: values().get("font_size") == 15)
            keys("drag:1020,45,1020,45", "ctrl+f", "text:no-such-setting", "Down", "Return", "Tab", "Page_Down")
            assert values()["font_size"] == 15
            keys("ctrl+f", "text:tab width", "Return", "Return", "text:8", "Return")
            until(lambda: values().get("tab_size") == 8)
            # Фильтр Modified не изменяет значения, Reset удаляет строку из результатов.
            keys("ctrl+f", "ctrl+a", "BackSpace", "Escape")
            keys("drag:1020,45,1020,45", "ctrl+f", "text:tab width", "Return", "F9")
            until(lambda: values().get("tab_size") == 4)
            keys("Return", "Down", "Tab")  # Пустой результат остаётся безопасным.
            assert values()["tab_size"] == 4
            keys("ctrl+w")
            print("ok   settings_dialog_global_search_modified_and_empty_results", flush=True)

            # Языковой проектный слой сохраняет приоритет над пользовательским значением.
            before_text = document.read_text()
            keys("ctrl+End", "Return", "Tab", "text:proof", "ctrl+s")
            until(lambda: document.read_text() == before_text + "\n      proof")
            assert project_settings.read_text() == '{"tab_size":8,"[cpp]":{"tab_size":6}}'
            print("ok   settings_dialog_project_language_override_is_preserved", flush=True)

            # Источник рядом с полем ведёт в настройки текущего проекта.
            keys("ctrl+comma", "ctrl+f", "text:tab width", "Return", "drag:437,170,437,170",
                 "sleep:0.4", "ctrl+End", "Return", "ctrl+s")
            until(lambda: project_settings.read_text().endswith("\n"))
            assert json.loads(project_settings.read_text())["[cpp]"]["tab_size"] == 6
            keys("ctrl+w")
            print("ok   settings_dialog_open_project_source", flush=True)

            resize(640, 400)
            keys("F6", "Return")
            until(lambda: values().get("menu_bar") is False)
            keys("drag:500,150,500,150")
            until(lambda: values().get("menu_bar") is True)
            before = path.read_text()
            keys("drag:500,150,500,150", "drag:230,110,230,110")
            assert path.read_text() == before
            keys("drag:300,150,300,150")
            until(lambda: values().get("menu_bar") is False)
            keys("Return", "Escape")
            until(lambda: values().get("menu_bar") is True)
            print("ok   settings_dialog_small_window", flush=True)

            keys("F7", "Down", "Down", "Down", "Down", "Down", "Return", "Page_Down", "Return")
            until(lambda: values().get("tab_size", 4) != 4)
            keys("F9", "Escape")
            print("ok   settings_dialog_small_window_dropdown", flush=True)

            keys("ctrl+comma", "ctrl+f", "text:autosave", "Return", "Return", "text:after delay", "Return")
            until(lambda: values().get("auto_save") == "after_delay")
            details_region = [sys.executable, str(here / "xpixels.py"), "hash", "185", "180", "415", "140"]

            def details_hash():
                return subprocess.check_output(details_region, text=True)

            collapsed = details_hash()
            keys("alt+d")
            until(lambda: details_hash() != collapsed)
            keys("Escape")
            until(lambda: details_hash() == collapsed)
            keys("alt+d")
            resize(1200, 800)
            keys("Escape", "ctrl+End", "text:!", "ctrl+s")
            until(lambda: document.read_text().endswith("proof!"))
            print("ok   settings_dialog_compact_details_expand_and_resize", flush=True)

            keys("ctrl+q")
            editor.wait(timeout=8)
            assert editor.returncode == 0
        except BaseException:
            log.flush()
            print((root / "editor.log").read_text(), file=sys.stderr)
            print(path.read_text(), file=sys.stderr)
            raise
        finally:
            if editor.poll() is None:
                editor.terminate()
                editor.wait(timeout=8)
    diagnostics = (root / "editor.log").read_text()
    assert "Sanitizer" not in diagnostics and "runtime error:" not in diagnostics, diagnostics
