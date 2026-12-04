#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Остановка владельца: popup, панели, оформление и отложенные правки без потери соседей."""
import json
import os
from pathlib import Path
import re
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


def until(predicate, message):
    deadline = time.monotonic() + 8
    while not predicate():
        assert time.monotonic() < deadline, message
        time.sleep(.02)


def color(value, present):
    def ready():
        result = subprocess.run([sys.executable, str(here / "xpixels.py"), "count",
                                 "0", "50", "1200", "650", value, "20"], capture_output=True)
        return (result.returncode == 0) == present
    until(ready, "Owner UI did not reach the expected state: " + value)


for scenario in ("ui", "deferred"):
    if os.environ.get("B3ED_E2E_FILTER", "") not in scenario:
        continue
    if scenario == "deferred" and not sys.platform.startswith("linux"):
        continue
    with tempfile.TemporaryDirectory(prefix="b3ed-plugin-owners-") as temporary:
        work = Path(temporary)
        config = work / "config/b3ed"
        (config / "themes").mkdir(parents=True)
        (config / "themes/probe.json").write_text(json.dumps({"base": "dark", "colors": {
            "background": "#000000", "current_line": "#000000", "diag_error": "#FF0000",
            "diag_info": "#00FF00", "list_selected": "#15E3AC"}}))
        (config / "settings.json").write_text(json.dumps({"hot_exit": False, "caret_blink": False,
            "auto_complete": False, "auto_save": "off", "color_theme": "themes/probe.json"}))
        (config / "keybindings.json").write_text(json.dumps([
            {"keys": [key], "command": command} for key, command in [
                ("f1", "plugin.alpha.ui"), ("f2", "plugin.beta.ui"), ("f3", "plugin.alpha.pick"),
                ("f4", "plugins.reload"), ("f5", "plugin.alpha.edit"), ("f6", "plugin.alpha.crash"),
                ("f7", "plugin.beta.edit"), ("f8", "plugins.show_panel"),
                ("f9", "plugin.alpha.mark"), ("f10", "plugin.beta.mark")]]))
        for owner in ("alpha", "beta"):
            plugin = config / "plugins" / owner
            plugin.mkdir(parents=True)
            commands = ("ui", "mark", "pick", "edit", "crash") if owner == "alpha" else ("ui", "mark", "edit")
            (plugin / "plugin.json").write_text(json.dumps({"api_version": 1, "id": owner,
                "name": owner.title(), "entry": "main.lua",
                "events": ["completion_requested"] if owner == "alpha" else [],
                "commands": [{"name": name, "title": name.title()} for name in commands]}))
            script = """local api=require('b3ed')
api.register_command('edit',function()
    api.edit({{start=0,finish=0,text=INSERT}})
    api.log('edit-applied')
end)
""".replace("INSERT", json.dumps("LATE" if owner == "alpha" else "B"))
            if owner == "alpha":
                script += """
api.register_command('crash',function() while true do end end)
api.register_command('ui',function()
    api.show_panel({id='report',title='Alpha Panel',text='ALPHA'})
    api.log('ui-ready')
end)
api.register_command('mark',function()
    api.set_decorations({id='marks',ranges={{start=0,finish=5}},color='error'})
    api.log('marks-ready')
end)
api.register_command('pick',function()
    api.quick_pick({items={{id='one',label='Owned choice'}}},function() api.log('picked') end)
    api.log('pick-ready')
end)
api.on('completion_requested',function(ctx)
    api.show_completions({start=0,finish=#ctx.text,items={{label='Owned completion',text='WRONG'}}})
    api.log('completion-ready')
end)
"""
            else:
                script += """
api.register_command('ui',function()
    api.show_panel({id='report',title='Beta Panel',text='BETA',show=false})
    api.log('ui-ready')
end)
api.register_command('mark',function()
    api.set_decorations({id='marks',ranges={{start=6,finish=10}},color='info'})
    api.log('marks-ready')
end)
"""
            (plugin / "main.lua").write_text(script)
        source = work / "source.txt"
        source.write_text("alpha beta" if scenario == "ui" else "base")
        environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                           XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"),
                           B3ED_LOG="debug")
        held = entered = None
        if scenario == "deferred":
            shim = work / "read_gate.so"
            subprocess.run(["cc", "-shared", "-fPIC", "-pthread", str(here / "read_gate.c"),
                            "-ldl", "-o", str(shim)], check=True)
            linked = subprocess.check_output(["ldd", str(binary)], text=True)
            asan = re.search(r"libasan\S* => (\S+)", linked)
            preload = ([asan[1]] if asan else []) + [str(shim)]
            control = work / "read"
            held, entered = [Path(str(control) + suffix) for suffix in (".hold", ".entered")]
            environment.update(LD_PRELOAD=":".join(preload), B3ED_E2E_READ_TARGET=str(source),
                               B3ED_E2E_READ_CONTROL=str(control))
        log_path = work / "editor.log"

        def logged(marker):
            until(lambda: marker in log_path.read_text(), "Missing owner event: " + marker)

        def reload():
            before = log_path.read_text().count("Loaded 2 plugin manifests")
            keys("F4")
            until(lambda: log_path.read_text().count("Loaded 2 plugin manifests") > before,
                  "Owners did not register after reload")

        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(source)], env=environment,
                                      stdout=log, stderr=subprocess.STDOUT)
            try:
                logged("Loaded 2 plugin manifests")
                if scenario == "ui":
                    keys("F1", "F2", "F9", "F10")
                    logged("beta: marks-ready")
                    color("330000", True)
                    color("003300", True)
                    keys("ctrl+space")
                    logged("alpha: completion-ready")
                    color("15E3AC", True)
                    keys("F6")
                    logged("plugin owner released: alpha")
                    color("15E3AC", False)
                    color("330000", False)
                    color("003300", True)
                    keys("F8", "text:Alpha")
                    color("15E3AC", False)
                    keys("ctrl+a", "text:Beta")
                    color("15E3AC", True)
                    keys("Return", "ctrl+a", "ctrl+c", "Escape", "ctrl+End", "ctrl+v", "ctrl+s")
                    until(lambda: source.read_text() == "alpha betaBETA", "Sibling panel was removed")
                    keys("ctrl+z", "ctrl+s")
                    until(lambda: source.read_text() == "alpha beta", "Owner teardown changed Undo")
                    print("ok   plugin_owner_crash_clears_completions_panels_and_decorations", flush=True)
                    reload()
                    keys("F3")
                    logged("alpha: pick-ready")
                    color("15E3AC", True)
                    keys("F6")
                    color("15E3AC", False)
                    assert "alpha: picked" not in log_path.read_text()
                    keys("ctrl+End", "text:!", "ctrl+s")
                    until(lambda: source.read_text() == "alpha beta!", "Owner picker kept editor focus")
                    print("ok   plugin_owner_crash_closes_picker_without_callback", flush=True)
                else:
                    for mode in ("crash", "reload"):
                        entered.unlink(missing_ok=True)
                        held.touch()
                        # Те же байты с новой ревизией диска: проверка не должна менять документ.
                        content = source.read_text()
                        replacement = work / "replacement.txt"
                        replacement.write_text(content)
                        replacement.replace(source)
                        until(entered.exists, "Disk verification did not enter the controlled read")
                        before = log_path.read_text().count("plugin edit deferred: owner=beta")
                        keys("F5", "F7")
                        until(lambda: log_path.read_text().count("plugin edit deferred: owner=beta") > before,
                              "Sibling edit did not wait for verification")
                        if mode == "crash":
                            keys("F6")
                            logged("plugin owner released: alpha pending_actions=1")
                        else:
                            reload()
                            logged("plugin owner released: beta pending_actions=1")
                        held.unlink()
                        if mode == "crash":
                            logged("beta: edit-applied")
                        keys("ctrl+s", "sleep:0.3")
                        expected = "Bbase"
                        until(lambda: source.read_text() == expected, "Stopped owner applied a delayed edit")
                        assert "alpha: edit-applied" not in log_path.read_text()
                        print("ok   plugin_owner_" + mode + "_cancels_owned_pending_edits", flush=True)
                        if mode == "crash":
                            reload()
                    keys("ctrl+z", "ctrl+s")
                    until(lambda: source.read_text() == "base", "Reload discarded the surviving edit history")
                keys("ctrl+q")
                assert editor.wait(timeout=10) == 0
                output = log_path.read_text()
                assert "Sanitizer" not in output and "runtime error:" not in output, output
            except BaseException:
                print(log_path.read_text(), file=sys.stderr)
                raise
            finally:
                if held:
                    held.unlink(missing_ok=True)
                if editor.poll() is None:
                    editor.terminate()
                    editor.wait(timeout=10)
