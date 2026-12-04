#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Меню плагинов: правая кнопка дерева, снимок цели, открытие, отмена и reload."""
import json
import os
from pathlib import Path
import re
import shutil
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


def keys(*steps):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)


def until(predicate, message):
    deadline = time.monotonic() + 6
    while not predicate():
        assert time.monotonic() < deadline, message
        time.sleep(.02)


def select(row):
    keys("ctrl+shift+e", "Home", *(["Down"] * row))


def last_action():
    keys("shift+F10", "Up", "Return", "sleep:0.3")


def navigation(visible):
    command = [sys.executable, str(here / "xpixels.py"), "count" if visible else "absent",
               "700", "80", "120", "180", "2B2D30", "5000"]
    if visible and subprocess.run(command, capture_output=True).returncode:
        keys("click:1100,15,1")
    subprocess.run(command, check=True)


with tempfile.TemporaryDirectory(prefix="b3ed-plugin-menus-") as temporary:
    root = Path(temporary)
    copied_binary = root / "b3ed"
    shutil.copy2(binary, copied_binary)
    binary = copied_binary
    for name in ("markdown", "targets", "cancel"):
        if os.environ.get("B3ED_E2E_FILTER", "") not in name:
            continue
        if name == "cancel" and not sys.platform.startswith("linux"):
            continue
        work = root / name
        project = work / "project"
        project.mkdir(parents=True)
        source, notes = project / "source.txt", project / "notes.MD"
        source.write_text("source")
        notes.write_text("# Title\n\nBody **bold**.\n")
        config = work / "config/b3ed"
        config.mkdir(parents=True)
        if name == "markdown":
            install_plugin(config, "markdown")
        settings = dict(hot_exit=False, git=False, lsp=False, caret_blink=False, auto_complete=False,
                        auto_save="off", file_dialogs="builtin", color_theme="dark", font_size=15, menu_bar=False)
        if name != "markdown":
            (project / "folder.md").mkdir()
            plugin = config / "plugins/menus"
            plugin.mkdir(parents=True)
            contributions = [
                dict(menu="context.sidebar", command="inspect", args=dict(mode="file"),
                     when=dict(kind="file", extensions=["md"]), open_document=True),
                dict(menu="context.sidebar", command="inspect", args=dict(mode="directory"), when=dict(kind="directory")),
                dict(menu="view", command="inspect", args=dict(mode="view")),
            ]
            (plugin / "plugin.json").write_text(json.dumps(dict(api_version=1, id="menus", name="Menus", entry="main.lua",
                activation_languages=[], requires_features=["ui.menus"], commands=[dict(name="inspect", title="Inspect"), dict(name="crash", title="Crash")],
                contributes=dict(menus=contributions))))
            (plugin / "main.lua").write_text('''local api=require("b3ed")
api.register_command("crash",function() while true do end end)
api.register_command("inspect",function(ctx,args)
    api.log("MENU "..api.json.encode({mode=args.mode,target=ctx.target,path=ctx.path or "",text=ctx.text or ""}))
end)
''')
        settings_path = config / "settings.json"
        settings_path.write_text(json.dumps(settings))
        (config / "keybindings.json").write_text(json.dumps([
            dict(keys=["f3"], command="app.reload_config"), dict(keys=["f9"], command="plugins.reload"),
            dict(keys=["f8"], command="app.open_menu", args=dict(id="view")),
            dict(keys=["f10"], command="plugin.menus.crash")]))
        env = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"), XDG_STATE_HOME=str(work / "state"),
                   XDG_DATA_HOME=str(work / "data"))
        held = entered = failed = None
        if name == "cancel":
            shim = work / "read_gate.so"
            subprocess.run(["cc", "-shared", "-fPIC", "-pthread", str(here / "read_gate.c"), "-ldl", "-o", str(shim)], check=True)
            linked = subprocess.check_output(["ldd", str(binary)], text=True)
            asan = re.search(r"libasan\S* => (\S+)", linked)
            preload = ([asan[1]] if asan else []) + [str(shim)]
            control = work / "read"
            held, entered, failed = [Path(str(control) + suffix) for suffix in (".hold", ".entered", ".fail")]
            env.update(LD_PRELOAD=":".join(preload), B3ED_E2E_READ_TARGET=str(notes), B3ED_E2E_READ_CONTROL=str(control))
        log_path = work / "editor.log"
        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(project), str(source)], env=env,
                                      stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))

                def events():
                    return [json.loads(line.split("MENU ", 1)[1]) for line in log_path.read_text().splitlines() if "MENU {" in line]

                if name == "markdown":
                    # Настоящий правый щелчок по ещё не открытому notes.MD, при активном source.txt.
                    keys("click:80,40,3", "Up", "Return", "sleep:0.7")
                    navigation(True)
                    keys("click:1000,650,1", "ctrl+a", "ctrl+c", "ctrl+1", "ctrl+End", "ctrl+v", "ctrl+s")
                    until(lambda: notes.read_text().endswith("Title\n\nBody bold.\n\n"), "Preview targeted the wrong document")
                    assert source.read_text() == "source"
                    keys("ctrl+a", "text:# Draft")
                    select(1)
                    last_action()
                    keys("click:1000,650,1", "ctrl+a", "ctrl+c", "ctrl+1", "ctrl+End", "ctrl+v", "ctrl+s")
                    until(lambda: notes.read_text() == "# DraftDraft\n\n", "Preview did not use unsaved buffer text")
                    settings["disabled_plugins"] = ["markdown"]
                    settings_path.write_text(json.dumps(settings))
                    keys("F3", "sleep:0.5")
                    navigation(False)
                    select(1)
                    last_action()  # Последним снова стал Refresh, предпросмотр не открывается.
                    navigation(False)
                elif name == "targets":
                    select(1)  # Каталог folder.md не подходит под фильтр расширения файла.
                    last_action()
                    until(lambda: len(events()) == 1, "Directory contribution did not run")
                    assert events()[0]["target"] == dict(source="sidebar", path=str(project / "folder.md"), is_directory=True)
                    assert events()[0]["mode"] == "directory" and events()[0]["path"] == str(source)
                    select(3)  # source.txt: ни один пункт расширения не подходит.
                    last_action()
                    assert len(events()) == 1
                    select(2)
                    last_action()
                    until(lambda: len(events()) == 2, "File contribution did not wait for opening")
                    assert events()[1]["mode"] == "file" and events()[1]["path"] == str(notes)
                    assert events()[1]["target"] == dict(source="sidebar", path=str(notes), is_directory=False)
                    keys("F8", "Up", "Return")
                    until(lambda: len(events()) == 3, "Main menu contribution did not run")
                    assert events()[2]["mode"] == "view" and events()[2]["target"]["source"] == "editor"
                    select(2)
                    keys("shift+F10", "F9", "sleep:0.4", "Escape")
                    assert len(events()) == 3, "Reload ran a stale menu action"
                    settings["disabled_plugins"] = ["menus"]
                    settings_path.write_text(json.dumps(settings))
                    keys("F3", "sleep:0.4")
                    select(2)
                    last_action()
                    assert len(events()) == 3, "Disabled plugin retained its menu"
                else:
                    for mode in ("navigate", "reload", "stopped", "error", "success"):
                        entered.unlink(missing_ok=True)
                        failed.unlink(missing_ok=True)
                        held.touch()
                        select(2)
                        last_action()
                        until(entered.exists, "Read did not reach controlled gate")
                        if mode == "navigate":
                            keys("ctrl+1", "ctrl+End", "text:!", "ctrl+s")
                        elif mode == "reload":
                            keys("F9", "sleep:0.3")
                        elif mode == "stopped":
                            keys("F10")
                            until(lambda: "plugin owner released: menus" in log_path.read_text(),
                                  "Stopped menu owner retained its contributions")
                        elif mode == "error":
                            failed.touch()
                        held.unlink()
                        time.sleep(.5)
                        if mode != "success":
                            assert not events(), "Cancelled or failed open invoked a plugin"
                            if mode in {"reload", "stopped"}:
                                keys("ctrl+w")
                            if mode == "stopped":
                                keys("F9", "sleep:0.3")
                        else:
                            until(lambda: len(events()) == 1, "Successful delayed open did not invoke the plugin")
                            assert events()[0]["path"] == str(notes)
                keys("ctrl+q")
                assert editor.wait(timeout=10) == 0
                assert "Sanitizer" not in log_path.read_text() and "runtime error:" not in log_path.read_text()
                print("ok   plugin_menus_" + name, flush=True)
            except BaseException:
                print(log_path.read_text(), flush=True)
                raise
            finally:
                if held:
                    held.unlink(missing_ok=True)
                if editor.poll() is None:
                    editor.terminate()
                    editor.wait(timeout=8)
