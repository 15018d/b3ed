#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Markdown: встроенный хост, нативный предпросмотр, навигация и дополнения через XTEST."""
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from process_state import children
from plugin_packages import install_plugin

here = Path(__file__).resolve().parent
if not os.environ.get("B3ED_E2E_IN_XVFB"):
    os.environ["B3ED_E2E_IN_XVFB"] = "1"
    os.execvp("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1600x1000x24", sys.executable, __file__, *sys.argv[1:]])
os.environ.pop("WAYLAND_DISPLAY", None)
os.environ["SDL_VIDEO_DRIVER"] = "x11"
source_binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/debug/src/app/b3ed").resolve()


def keys(*steps):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)


def navigation(visible):
    # Правая панель шириной 520 px: фон её оглавления отличается от редактора.
    command = [sys.executable, str(here / "xpixels.py"), "count" if visible else "absent",
               "700", "80", "120", "180", "2B2D30", "5000"]
    if visible and subprocess.run(command, capture_output=True).returncode:
        keys("click:1100,45,1")  # В узкой панели оглавление раскрывается явно.
    subprocess.run(command, check=True)


scenarios = ["markdown_installation", "markdown_docks", "markdown_snippet", "markdown_auto_completion", "markdown_tags", "markdown_edit_lists",
             "markdown_large_selections", "markdown_preview_keyboard", "markdown_preview_copy",
             "markdown_preview", "markdown_lifecycle", "completion_escape", "completion_move"]
with tempfile.TemporaryDirectory(prefix="b3ed-markdown-") as temporary:
    root = Path(temporary)
    binary = root / "b3ed"
    shutil.copy2(source_binary, binary)
    for name in scenarios:
        if os.environ.get("B3ED_E2E_FILTER", "") not in name:
            continue
        work = root / name
        cfg = work / "config/b3ed"
        cfg.mkdir(parents=True)
        if name != "markdown_installation":
            install_plugin(cfg, "markdown")
        settings = {"hot_exit": False, "caret_blink": False, "git": False, "lsp": False,
                    "auto_complete": False, "smart_indent": True, "font_size": 15, "file_dialogs": "builtin"}
        if name == "markdown_auto_completion":
            settings["auto_complete"] = True
        (cfg / "settings.json").write_text(json.dumps(settings))
        if name == "markdown_docks":
            settings["terminal_shell"] = ["/bin/sh"]
            (cfg / "settings.json").write_text(json.dumps(settings))
            shutil.copytree(here.parent.parent / "examples/plugins/output_panel", cfg / "plugins/output_panel")
        bindings = [("f3", "app.reload_config"), ("f6", "plugin.markdown.preview"), ("f7", "plugin.markdown.outline"),
                    ("f8", "plugin.markdown.bold"), ("f9", "plugins.reload"), ("f10", "terminal.toggle"),
                    ("f11", "plugin.output_panel.summary")]
        (cfg / "keybindings.json").write_text(json.dumps([{"keys": [key], "command": command} for key, command in bindings]))
        source = "# First\n\nText **bold** with `code`.\n\n## Second\n\n#todo\n"
        if name == "markdown_installation":
            source += "\nUnicode: é🙂\n"
        elif name == "markdown_snippet":
            source = "/he"
        elif name == "markdown_auto_completion":
            source = ""
        elif name == "markdown_edit_lists":
            source = "- [x] done"
        elif name == "markdown_large_selections":
            source = "saved saved\n\n" + ("padding" * 36 + "\n") * 4200
        elif name == "markdown_tags":
            source = "#todo\n#topic\n\n#to"
        elif name.startswith("completion_"):
            source = "abc"
            plugin = cfg / "plugins/delayed"
            plugin.mkdir(parents=True)
            (plugin / "plugin.json").write_text(json.dumps({"api_version": 1, "id": "delayed", "name": "Delayed",
                "entry": "main.lua", "events": ["completion_requested"]}))
            (plugin / "main.lua").write_text('''
local api = require("b3ed")
api.on("completion_requested", function(ctx)
    api.start_task({id="completion"}, function() api.task_sleep(600); return true end, function()
        api.show_completions({start=0, finish=#ctx.text, items={{label="Delayed", text="WRONG"}}})
        api.log("completion delivered")
    end)
end)
''')
        path = work / ("notes.md" if name.startswith("markdown_") else "source.txt")
        path.write_text(source)
        environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"), XDG_STATE_HOME=str(work / "state"),
                           XDG_DATA_HOME=str(work / "data"))
        log_path = work / "editor.log"
        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(path)], env=environment, stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))

                def saved(expected):
                    keys("ctrl+s", "sleep:0.2")
                    assert path.read_text() == expected, (name, path.read_text(), expected)

                if name == "markdown_installation":
                    assert "Loaded 0 plugin manifests" in log_path.read_text(), log_path.read_text()
                    assert not children(editor.pid), "Clean editor started a plugin host"
                    keys("ctrl+End", "text:typed")
                    saved(source + "typed")
                    keys("ctrl+z")
                    saved(source)
                    keys("ctrl+shift+z")
                    saved(source + "typed")
                    keys("ctrl+End", "text: unsaved")
                    install_plugin(cfg, "markdown")
                    keys("F9", "sleep:0.6", "F6", "sleep:0.8")
                    navigation(True)
                    shutil.rmtree(cfg / "plugins/markdown")
                    keys("F9", "sleep:0.6")
                    navigation(False)
                    assert not children(editor.pid), "Removed plugin retained its host"
                    saved(source + "typed unsaved")
                    install_plugin(cfg, "markdown")
                    keys("F9", "sleep:0.6", "F6", "sleep:0.8")
                    navigation(True)
                    keys("ctrl+1")
                elif name == "markdown_docks":
                    keys("F6", "sleep:0.6", "F10", "sleep:0.4")
                    navigation(True)
                    marker = work / "terminal.txt"
                    keys("text:printf ready > " + str(marker), "Return", "sleep:0.3")
                    assert marker.read_text() == "ready", "Terminal did not accept input beside preview"
                    keys("F10", "F11", "sleep:0.4")
                    navigation(True)
                    keys("F10", "sleep:0.3")
                    navigation(True)
                    keys("click:1000,250,1", "ctrl+a", "ctrl+c", "ctrl+1", "ctrl+End", "ctrl+v")
                    saved(source + "First\n\nText bold with code.\n\nSecond\n\n#todo\n\n")
                    keys("click:1000,250,1", "Escape", "F10", "text:printf alive > " + str(marker), "Return", "sleep:0.3")
                    assert marker.read_text() == "alive", "Hiding preview disrupted the terminal"
                    keys("ctrl+1", "F6", "sleep:0.4")
                    navigation(True)
                    keys("ctrl+shift+p", "text:Plugins: Hide Panel", "Return", "sleep:0.3")
                    navigation(False)
                elif name == "markdown_snippet":
                    keys("ctrl+End", "ctrl+space", "sleep:0.8", "Return")
                    saved("## Title\n")
                    keys("ctrl+z")
                    saved(source)
                    keys("ctrl+End", "ctrl+space", "sleep:0.8", "Return", "text:Section", "Tab")
                    saved("## Section\n")
                elif name == "markdown_auto_completion":
                    keys("text:/he", "sleep:0.8", "Return", "text:Section", "Tab")
                    saved("## Section\n")
                elif name == "markdown_tags":
                    keys("ctrl+End", "ctrl+space", "sleep:0.8", "Return")
                    saved("#todo\n#topic\n\n#todo")
                    keys("ctrl+z")
                    saved(source)
                elif name == "markdown_edit_lists":
                    keys("ctrl+End", "Return", "text:Next", "Return", "Return")
                    saved("- [x] done\n- [ ] Next\n")
                    keys("ctrl+Home", "ctrl+Return")
                    saved("- [ ] done\n- [ ] Next\n")
                    keys("ctrl+z")
                    saved("- [x] done\n- [ ] Next\n")
                elif name == "markdown_large_selections":
                    keys("ctrl+Home", "shift+End", "text:draft draft",
                         "ctrl+Home", "ctrl+d", "ctrl+d", "F8", "sleep:0.6")
                    unchanged = source.replace("saved saved", "draft draft", 1)
                    formatted = source.replace("saved saved", "**draft** **draft**", 1)
                    assert path.read_text() == source, "Formatting must target the unsaved buffer"
                    saved(formatted)
                    keys("ctrl+z")
                    saved(unchanged)
                    keys("ctrl+Home", "ctrl+d", "ctrl+d")
                    hosts = children(editor.pid)
                    assert len(hosts) == 1, hosts
                    # Оставляем запрос форматирования в работе, пока UI меняет версию буфера.
                    os.kill(hosts[0], signal.SIGSTOP)
                    try:
                        keys("F8", "sleep:0.15", "ctrl+Home", "text:!")
                    finally:
                        os.kill(hosts[0], signal.SIGCONT)
                    deadline = time.monotonic() + 3
                    while "document changed; result discarded" not in log_path.read_text():
                        assert time.monotonic() < deadline, log_path.read_text()
                        time.sleep(0.02)
                    saved("!" + unchanged)
                elif name == "markdown_preview_keyboard":
                    keys("F6", "sleep:0.8", "drag:1000,650,1000,650", "Tab", "Down", "Return", "text:Keyboard")
                    saved(source.replace("## Second", "Keyboard"))
                elif name == "markdown_preview_copy":
                    keys("F6", "sleep:0.8", "drag:1000,650,1000,650", "ctrl+a", "ctrl+c", "ctrl+1", "ctrl+End", "ctrl+v")
                    saved(source + "First\n\nText bold with code.\n\nSecond\n\n#todo\n\n")
                elif name == "markdown_preview":
                    keys("F6", "sleep:0.8")
                    navigation(True)
                    keys("drag:1000,650,1000,650", "text:WRONG", "BackSpace", "ctrl+a", "ctrl+v")
                    saved(source)
                    keys("ctrl+1", "F7", "sleep:0.8", "text:Second", "Return", "sleep:0.3", "text:Replaced")
                    updated = source.replace("## Second", "Replaced")
                    saved(updated)
                    keys("ctrl+a", "text:# Updated", "sleep:0.8")
                    # Щелчок по первому заголовку обновлённого оглавления выделяет исходник.
                    keys("drag:710,110,710,110", "text:Navigated")
                    saved("Navigated")
                elif name == "markdown_lifecycle":
                    keys("F6", "sleep:0.8")
                    navigation(True)
                    keys("F9", "sleep:0.8")
                    navigation(False)
                    keys("F6", "sleep:0.8")
                    navigation(True)
                    keys("ctrl+w", "sleep:0.5")
                    navigation(False)
                    keys("ctrl+o", "sleep:0.2", "ctrl+a", "text:" + str(path), "Return", "sleep:0.6", "F6", "sleep:0.8")
                    navigation(True)
                    settings["disabled_plugins"] = ["markdown"]
                    (cfg / "settings.json").write_text(json.dumps(settings))
                    keys("F3", "sleep:0.8")
                    navigation(False)
                else:
                    keys("ctrl+End", "ctrl+space")
                    if name == "completion_escape":
                        keys("Escape")
                    else:
                        keys("Left", "sleep:0.1", "Right")
                    keys("sleep:1", "Return")
                    saved("abc\n")
                    assert "completion delivered" in log_path.read_text(), log_path.read_text()
                keys("ctrl+q")
                assert editor.wait(timeout=10) == 0
                contents = log_path.read_text()
                assert "Sanitizer" not in contents and "runtime error:" not in contents, contents
                print("ok   " + name, flush=True)
            except BaseException:
                print(log_path.read_text(), flush=True)
                raise
            finally:
                if editor.poll() is None:
                    editor.terminate()
                    try:
                        editor.wait(timeout=8)
                    except subprocess.TimeoutExpired:
                        editor.kill()
                        editor.wait(timeout=8)
