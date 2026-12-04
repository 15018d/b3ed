#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Команды владельцев: reload/disable обновляют открытую палитру и сохраняют соседей."""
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
        assert time.monotonic() < deadline, "Command owners did not reach the expected state"
        time.sleep(.02)


def matches(expected):
    def ready():
        probe = subprocess.run([sys.executable, str(here / "xpixels.py"), "count",
                                "0", "0", "1200", "200", "15E3AC", "1000"], capture_output=True)
        return (probe.returncode == 0) == expected
    until(ready)


with tempfile.TemporaryDirectory(prefix="b3ed-command-owners-") as temporary:
    work = Path(temporary)
    config = work / "config/b3ed"
    (config / "themes").mkdir(parents=True)
    (config / "themes/probe.json").write_text(json.dumps({
        "base": "dark", "colors": {"list_selected": "#15E3AC"}}))
    settings = {"hot_exit": False, "caret_blink": False, "color_theme": "themes/probe.json"}
    settings_file = config / "settings.json"
    settings_file.write_text(json.dumps(settings))
    (config / "keybindings.json").write_text(json.dumps([
        {"keys": ["f6"], "command": "plugin.alpha.run"},
        {"keys": ["f7"], "command": "plugin.beta.run"},
        {"keys": ["f8"], "command": "plugins.reload"},
        {"keys": ["f9"], "command": "app.reload_config"},
        {"keys": ["f10"], "command": "plugin.alpha.crash"},
        {"keys": ["f11"], "command": "plugin.alpha.soft"}]))

    def plugin(owner, local, title, text):
        root = config / "plugins" / owner
        root.mkdir(parents=True, exist_ok=True)
        (root / "plugin.json").write_text(json.dumps({"api_version": 1, "id": owner,
            "name": owner.title(), "entry": "main.lua", "requires_features": ["editor.commands"],
            "commands": [{"name": local, "title": title},
                         {"name": "crash", "title": "Crash"}, {"name": "soft", "title": "Soft Failure"}]}))
        (root / "main.lua").write_text(
            "b3ed.register_command(" + json.dumps(local) + ",function() "
            "b3ed.run_command('editor.insert',{text=" + json.dumps(text) + "});"
            "b3ed.log(" + json.dumps("owned:" + local) + ") end)\n"
            "b3ed.register_command('crash',function() while true do end end)\n"
            "b3ed.register_command('soft',function() error('soft owner failure') end)")

    plugin("alpha", "run", "Probe", "A")
    plugin("beta", "run", "Probe", "B")
    source = work / "source.txt"
    source.write_text("")
    log_path = work / "editor.log"
    environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"),
                       XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"),
                       B3ED_LOG="debug")

    def reload(count, key, change=None):
        marker = f"Loaded {count} plugin manifests"
        before = log_path.read_text().count(marker)
        if change:
            settings.update(change)
            settings_file.write_text(json.dumps(settings))
        keys(key)
        until(lambda: log_path.read_text().count(marker) > before)

    def palette(query, present):
        keys("ctrl+shift+p", "text:" + query)
        matches(present)

    def invoke(owner, local, expected, *steps):
        marker = owner + ": owned:" + local
        before = log_path.read_text().count(marker)
        keys(*steps)
        until(lambda: log_path.read_text().count(marker) > before)
        keys("ctrl+s")
        until(lambda: source.read_text() == expected)

    with log_path.open("w") as log:
        editor = subprocess.Popen([str(binary), "--no-session", str(source)],
                                  env=environment, stdout=log, stderr=subprocess.STDOUT)
        try:
            until(lambda: "Loaded 2 plugin manifests" in log_path.read_text())
            palette("Alpha: Probe", True)
            reload(1, "F9", {"disabled_plugins": ["alpha"]})
            matches(False)
            invoke("beta", "run", "B", "Escape", "F7")
            print("ok   command_owner_disable_removes_palette_entry_and_preserves_sibling", flush=True)
            reload(2, "F9", {"disabled_plugins": []})
            palette("Alpha: Probe", True)
            invoke("alpha", "run", "BA", "Return")
            print("ok   command_owner_reenable_registers_fresh_commands", flush=True)
            palette("Alpha: Probe", True)
            plugin("alpha", "replacement", "Replacement", "R")
            reload(2, "F8")
            matches(False)
            keys("ctrl+a", "text:Alpha: Replacement")
            matches(True)
            invoke("alpha", "replacement", "BAR", "Return")
            keys("ctrl+z", "ctrl+s")
            until(lambda: source.read_text() == "BA")
            invoke("beta", "run", "BAB", "F7")
            print("ok   command_owner_reload_replaces_names_and_preserves_core_undo", flush=True)
            palette("Beta: Probe", True)
            reload(0, "F9", {"plugins": False})
            matches(False)
            keys("ctrl+a", "text:Save All")
            matches(True)
            keys("Escape")
            reload(2, "F9", {"plugins": True})
            palette("Alpha: Replacement", True)
            invoke("alpha", "replacement", "BABR", "Return")
            print("ok   command_owner_disable_all_preserves_core_and_reload_recovers", flush=True)
            palette("Alpha: Replacement", True)
            before = log_path.read_text().count("soft owner failure")
            keys("F11")
            until(lambda: log_path.read_text().count("soft owner failure") > before)
            matches(True)
            print("ok   command_owner_recoverable_error_keeps_registrations", flush=True)
            keys("F10")
            matches(False)
            invoke("beta", "run", "BABRB", "Escape", "F7")
            keys("ctrl+z", "ctrl+s")
            until(lambda: source.read_text() == "BABR")
            print("ok   command_owner_crash_removes_palette_entry_and_preserves_sibling_and_undo", flush=True)
            reload(2, "F8")
            palette("Alpha: Replacement", True)
            invoke("alpha", "replacement", "BABRR", "Return")
            print("ok   command_owner_reload_recovers_crashed_owner", flush=True)
            alpha_manifest = config / "plugins/alpha/plugin.json"
            manifest = json.loads(alpha_manifest.read_text())
            manifest["dependencies"] = ["beta"]
            alpha_manifest.write_text(json.dumps(manifest))
            (config / "plugins/beta/main.lua").write_text("error('dependency activation failed')")
            reload(2, "F8")
            before = log_path.read_text().count("plugin owner released: beta")
            palette("Alpha: Replacement", True)
            keys("Return")
            until(lambda: log_path.read_text().count("plugin owner released: beta") > before)
            palette("Alpha: Replacement", False)
            keys("ctrl+a", "text:Beta: Probe")
            matches(False)
            keys("Escape", "ctrl+End", "text:!", "ctrl+s")
            until(lambda: source.read_text() == "BABRR!")
            keys("ctrl+z", "ctrl+s")
            until(lambda: source.read_text() == "BABRR")
            print("ok   command_owner_failed_dependency_releases_both_owners_and_preserves_core", flush=True)
            keys("ctrl+q")
            assert editor.wait(timeout=10) == 0, log_path.read_text()
            output = log_path.read_text()
            assert "Sanitizer" not in output and "runtime error:" not in output, output
        except BaseException:
            print(log_path.read_text(), file=sys.stderr)
            raise
        finally:
            if editor.poll() is None:
                editor.terminate()
                try:
                    editor.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    editor.kill()
                    editor.wait()
