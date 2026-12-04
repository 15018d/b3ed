#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Интерактивные формы Notes: настоящий ввод, исходный буфер и отмена владельца."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

here = Path(__file__).resolve().parent
if not os.environ.get("B3ED_E2E_IN_XVFB"):
    os.environ["B3ED_E2E_IN_XVFB"] = "1"
    os.execvp("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1600x1000x24", sys.executable, __file__, *sys.argv[1:]])
os.environ.pop("WAYLAND_DISPLAY", None)
os.environ["SDL_VIDEO_DRIVER"] = "x11"
source_binary = Path(sys.argv[1] if len(sys.argv) > 1 else "build/debug/src/app/b3ed").resolve()


def keys(*steps):
    subprocess.run([sys.executable, str(here / "xkeys.py"), *steps], check=True)


def until(predicate, message):
    deadline = time.monotonic() + 10
    while not predicate():
        assert time.monotonic() < deadline, message
        time.sleep(0.02)


scenarios = ["forms_create_save", "forms_load_undo", "forms_path_guard", "forms_conflict", "forms_focus",
             "forms_mouse", "forms_input_reject", "forms_disabled",
             "forms_preserve_input", "forms_button_focus", "forms_double_accept", "forms_close", "forms_replace",
             "forms_fanout", "forms_fanout_close", "forms_command_close", "forms_pick_close",
             "forms_edit_cancel", "forms_close_document", "forms_cancel_retry", "forms_reload", "forms_disable",
             "forms_host_failure", "forms_foreign_host_failure", "forms_quit"]
with tempfile.TemporaryDirectory(prefix="b3ed-forms-") as temporary:
    root = Path(temporary)
    binary = root / "b3ed"
    shutil.copy2(source_binary, binary)  # Готовая копия не меняется при параллельной сборке.
    for name in scenarios:
        if os.environ.get("B3ED_E2E_FILTER", "") not in name:
            continue
        work = root / name
        cfg = work / "config/b3ed"
        plugin = cfg / "plugins/notes"
        plugin.parent.mkdir(parents=True)
        shutil.copytree(here.parent.parent / "examples/plugins/notes", plugin)
        note = work / "note é.txt"
        if name in {"forms_load_undo", "forms_path_guard", "forms_conflict", "forms_focus", "forms_input_reject", "forms_disabled"}:
            note.write_text("Заметка é🙂\n")
        a, b = work / "a.txt", work / "b.txt"
        a.write_text("draft\n")
        b.write_text("other\n")
        settings = {"hot_exit": False, "caret_blink": False, "git": False, "lsp": False, "auto_complete": False,
                    "plugin_settings": {"notes": {"path": str(note)}}}
        (cfg / "settings.json").write_text(json.dumps(settings))
        bindings = [("f2", "plugins.show_panel"), ("f3", "app.reload_config"), ("f4", "plugins.cancel_tasks"),
                    ("f6", "plugin.notes.open"), ("f7", "app.save_all"), ("f8", "plugins.close_panel"),
                    ("f9", "plugins.reload"), ("f10", "plugin.notes.probe"),
                    ("f11", "plugin.notes.replace_form"), ("f12", "plugin.notes.fail"),
                    ("ctrl+alt+o", "plugin.notes.output"), ("ctrl+alt+h", "plugins.hide_panel"),
                    ("ctrl+alt+n", "plugins.form_next"), ("ctrl+alt+p", "plugins.form_previous"),
                    ("ctrl+alt+a", "plugins.form_accept")]
        if name == "forms_foreign_host_failure":
            bindings.append(("ctrl+alt+f", "plugin.notes.foreign_form"))
        (cfg / "keybindings.json").write_text(json.dumps([{"keys": [key], "command": command} for key, command in bindings]))
        manifest = json.loads((plugin / "plugin.json").read_text())
        for command in ("probe", "replace_form", "fail", "output", "fanout", "relay", "pick"):
            manifest["commands"].append({"name": command, "title": command})
        if name == "forms_foreign_host_failure":
            for command in ("foreign_form", "foreign_action"):
                manifest["commands"].append({"name": command, "title": command})
            broken = cfg / "plugins/broken"
            broken.mkdir()
            (broken / "plugin.json").write_text(json.dumps({"api_version": 1, "id": "broken",
                "name": "Broken", "entry": "main.lua", "commands": [{"name": "fail", "title": "Fail"}]}))
            (broken / "main.lua").write_text("b3ed.register_command('fail',function() while true do end end)")
        (plugin / "plugin.json").write_text(json.dumps(manifest))
        delayed = name in {"forms_focus", "forms_double_accept", "forms_close", "forms_replace", "forms_edit_cancel",
                           "forms_close_document", "forms_cancel_retry", "forms_reload", "forms_disable", "forms_host_failure", "forms_quit", "forms_command_close"}
        with (plugin / "main.lua").open("a") as script:
            script.write("\nlocal waiting=0\nlocal form_action=nil\n")
            if delayed:
                script.write('''
for _,name in ipairs({"read_text_file","create_text_file","replace_text_file"}) do
    local operation=api[name]
    api[name]=function(options) waiting=waiting+1;api.task_sleep(1200);return operation(options) end
end
''')
            script.write('''
api.register_command("probe",function() api.log("waiting|"..waiting) end)
api.register_command("fail",function() while true do end end)
api.register_command("output",function() api.show_panel({id="output",title="Output",text="output",focus=true}) end)
api.register_command("relay",function(_,args) api.run_command("plugin.notes.create",args) end)
api.register_command("pick",function() api.quick_pick({items={{id="a",label="A"}}},function() api.log("picked") end) end)
api.register_command("fanout",function(ctx,args)
    api.start_task({id="first"},function() api.task_sleep(100);return true end,function() api.log("first complete") end)
    api.start_task({id="second"},function()
        waiting=waiting+1;api.task_sleep(1200)
        return api.create_text_file({path=args.path,text=ctx.text})
    end,function(_,result) assert(result.ok and result.value.ok);api.log("second complete") end)
end)
api.register_command("replace_form",function(ctx)
    if form_action then
        api.show_form({id="note",title="Lifetime",focus=true,
            fields={{id="path",label="Path",text=ctx.settings.path}},actions={{id="go",label="Go",command=form_action}}})
        return
    end
    api.show_form({id="note",title="Replacement",focus=true,
    fields={{id="path",label="Path",text=ctx.settings.path}},actions={
        {id="disabled",label="Disabled",command="create",disabled=true},
        {id="load",label="Load",command="load"}}}) end)
''')
            if name.startswith("forms_fanout") or name in {"forms_command_close", "forms_pick_close"}:
                command = "fanout" if name.startswith("forms_fanout") else "relay" if name == "forms_command_close" else "pick"
                script.write(f'form_action = "{command}"\n')
            if name == "forms_foreign_host_failure":
                script.write('''
local attempts=0
api.register_command("foreign_form",function()
    api.show_form({id="foreign",title="Foreign owner",focus=true,
        fields={{id="probe",label="Probe",text=""}},
        actions={{id="run",label="Run",command="foreign_action"}}})
end)
api.register_command("foreign_action",function()
    attempts=attempts+1
    api.log("foreign attempt:"..attempts)
    if attempts==1 then api.run_command("plugin.broken.fail") end
end)
''')
        environment = dict(os.environ, XDG_CONFIG_HOME=str(work / "config"), XDG_STATE_HOME=str(work / "state"), XDG_DATA_HOME=str(work / "data"))
        log_path = work / "editor.log"
        with log_path.open("w") as log:
            editor = subprocess.Popen([str(binary), "--no-session", str(b), str(a)], env=environment, stdout=log, stderr=subprocess.STDOUT)
            try:
                time.sleep(float(os.environ.get("B3ED_E2E_STARTUP", "3")))

                def log_has(text):
                    until(lambda: text in log_path.read_text(), text)

                def pending():
                    for _ in range(40):
                        keys("F10", "sleep:0.02")
                        if "waiting|1" in log_path.read_text():
                            return
                    raise AssertionError("Form did not start its cancellable operation")

                def show():
                    keys("F2", "Return", "sleep:0.1")

                def save_buffers():
                    keys("F7", "sleep:0.2")

                keys("F6", "sleep:0.3")
                if name == "forms_foreign_host_failure":
                    keys("ctrl+alt+f", "Return")
                    log_has("notes: foreign attempt:1")
                    log_has("broken: Plugin exceeded")
                    keys("Return")
                    log_has("notes: foreign attempt:2")
                    assert a.read_text() == "draft\n" and b.read_text() == "other\n"
                elif name.startswith("forms_fanout") or name in {"forms_command_close", "forms_pick_close"}:
                    keys("F11", "sleep:0.2", "Return")
                    if name.startswith("forms_fanout"):
                        log_has("notes: first complete")
                        if name == "forms_fanout":
                            keys("Return")  # Первая завершённая задача ещё не разблокирует форму.
                            log_has("notes: second complete")
                            keys("F10", "sleep:0.1")
                            assert "waiting|1" in log_path.read_text() and "waiting|2" not in log_path.read_text()
                            assert note.read_text() == "draft\n"
                    elif name == "forms_command_close":
                        pending()
                    else:
                        time.sleep(0.2)
                    if name != "forms_fanout":
                        keys("F8", "sleep:1.4", "F10", "sleep:0.1")
                        assert not note.exists() and "notes: picked" not in log_path.read_text()
                        log_has("waiting|")
                elif name == "forms_create_save":
                    keys("Tab", "Tab", "Return")
                    log_has("notes: Note created")
                    assert note.read_text() == "draft\n"
                    keys("Escape", "ctrl+End", "text:X")
                    show()
                    keys("Tab", "Tab", "Tab", "Return")
                    log_has("notes: Note saved")
                    assert note.read_text() == "draft\nX"
                elif name == "forms_load_undo":
                    keys("Return")
                    log_has("notes: Note loaded")
                    keys("Escape")
                    save_buffers()
                    assert a.read_text() == "Заметка é🙂\n"
                    keys("ctrl+z")
                    save_buffers()
                    assert a.read_text() == "draft\n"
                elif name in {"forms_path_guard", "forms_conflict"}:
                    keys("Return")
                    log_has("notes: Note loaded")
                    keys("Escape", "ctrl+End", "text:X")
                    show()
                    if name == "forms_path_guard":
                        keys("ctrl+a", "text:" + str(work / "different.txt"), "Tab", "Tab", "Tab", "Return")
                        log_has("notes: Load or create the selected path before saving")
                        assert not (work / "different.txt").exists()
                        assert note.read_text() == "Заметка é🙂\n"
                    else:
                        note.write_text("external\n")
                        keys("Tab", "Tab", "Tab", "Return")
                        log_has("notes: Note save failed (conflict)")
                        assert note.read_text() == "external\n"
                elif name == "forms_focus":
                    keys("Return")
                    pending()
                    keys("Escape", "ctrl+Tab", "ctrl+End", "text:P")
                    log_has("notes: Note loaded")
                    keys("text:Q")
                    save_buffers()
                    assert a.read_text() == "Заметка é🙂\n"
                    assert b.read_text() == "other\nPQ"
                elif name == "forms_preserve_input":
                    text = str(work / "typed.txt")
                    keys("ctrl+a", "text:" + text, "ctrl+alt+o", "sleep:0.2")
                    show()
                    keys("ctrl+a", "ctrl+c", "Escape", "ctrl+End", "ctrl+v")
                    save_buffers()
                    assert a.read_text() == "draft\n" + text
                elif name == "forms_button_focus":
                    keys("Tab", "Tab", "text:WRONG", "ctrl+v")
                    save_buffers()
                    assert a.read_text() == "draft\n"
                    keys("Escape", "ctrl+End", "ctrl+alt+h", "ctrl+alt+n", "ctrl+alt+p", "ctrl+alt+a", "text:VISIBLE")
                    save_buffers()
                    assert a.read_text() == "draft\nVISIBLE" and not note.exists()
                elif name == "forms_mouse":
                    keys("drag:600,600,600,600")
                    log_has("notes: Note created")
                    assert note.read_text() == "draft\n"
                elif name == "forms_input_reject":
                    keys("Escape", "ctrl+a", "ctrl+c", "F6", "sleep:0.2", "ctrl+a", "ctrl+v", "Return", "sleep:0.2")
                    assert "notes: Note loaded" not in log_path.read_text()
                    keys("ctrl+z", "Return")
                    log_has("notes: Note loaded")
                elif name == "forms_disabled":
                    keys("F11", "sleep:0.2", "drag:300,600,300,600", "sleep:0.2")
                    assert "notes: Note created" not in log_path.read_text() and "notes: Note loaded" not in log_path.read_text()
                    keys("Return")
                    log_has("notes: Note loaded")
                else:
                    keys("Tab", "Tab", "Return")
                    pending()
                    if name == "forms_double_accept":
                        keys("Return", "Return")
                        log_has("notes: Note created")
                        keys("F10")
                        log_has("waiting|1")
                        assert "Note create failed" not in log_path.read_text()
                    else:
                        if name == "forms_close":
                            keys("F8")
                        elif name == "forms_replace":
                            keys("F11")
                        elif name == "forms_edit_cancel":
                            keys("Escape", "ctrl+End", "text:X")
                        elif name == "forms_close_document":
                            keys("Escape", "ctrl+w")
                        elif name == "forms_cancel_retry":
                            keys("F4")
                        elif name == "forms_reload":
                            keys("F9")
                        elif name == "forms_disable":
                            settings["disabled_plugins"] = ["notes"]
                            (cfg / "settings.json").write_text(json.dumps(settings))
                            keys("F3")
                        elif name == "forms_host_failure":
                            keys("F12")
                        elif name == "forms_quit":
                            keys("ctrl+q")
                        time.sleep(1.4)
                        assert not note.exists(), name + ": cancelled write published"
                        assert "notes: Note created" not in log_path.read_text()
                        if name == "forms_cancel_retry":
                            keys("Return")
                            log_has("notes: Note created")
                if name != "forms_quit":
                    save_buffers()
                    keys("ctrl+q")
                assert editor.wait(timeout=8) == 0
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
